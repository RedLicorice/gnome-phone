/* cam-focus: see cam-focus.h. */
#include "cam-focus.h"

#include <string.h>

/* libcamera's AfMode, AfTrigger, AfMetering and AfState values (control_ids.yaml) */
enum { AF_MODE_MANUAL = 0, AF_MODE_AUTO = 1, AF_MODE_CONTINUOUS = 2 };
enum { AF_TRIGGER_START = 0, AF_TRIGGER_CANCEL = 1 };
enum { AF_METERING_AUTO = 0, AF_METERING_WINDOWS = 1 };
enum { AF_STATE_IDLE = 0, AF_STATE_SCANNING = 1, AF_STATE_FOCUSED = 2, AF_STATE_FAILED = 3 };

/* LensPosition is in dioptres; the phones' tuning files map the lens' range onto 0 … this (Af maxDioptres) */
#define LENS_MAX_DIOPTRES 10.0
/* the side of a tapped focus region, a fraction of the frame's sides */
#define TAP_REGION 0.2

struct _CamFocus {
  GObject        parent;
  GSettings     *settings;
  GstElement    *src;            /* libcamerasrc: its autofocus controls and metadata */

  /* the main thread's */
  char          *camera_id;
  gboolean       streaming, hold;
  gint           has_lens;       /* atomic: the streaming thread reads it */
  CamFocusMode   mode;
  CamFocusState  state;
  CamAfReason    reason;
  double         manual;         /* MANUAL's position, 0 … 1 */

  /* the streaming thread's: the last AfState seen, and whether a note about it is on its way */
  gint           af_state;       /* atomic */
};

G_DEFINE_FINAL_TYPE (CamFocus, cam_focus, G_TYPE_OBJECT)

enum { SIG_STATE, N_SIGNALS };
enum { PROP_0, PROP_AVAILABLE, N_PROPS };
static guint signals[N_SIGNALS];
static GParamSpec *props[N_PROPS];

CamFocus *
cam_focus_new (GSettings *settings)
{
  CamFocus *self = g_object_new (CAM_TYPE_FOCUS, NULL);

  self->settings = g_object_ref (settings);
  return self;
}

void
cam_focus_set_source (CamFocus *self, GstElement *src)
{
  g_set_object (&self->src, src);
}

static gboolean
src_has (CamFocus *self, const char *property)
{
  return self->src && g_object_class_find_property (G_OBJECT_GET_CLASS (self->src), property);
}

static void
set_state (CamFocus *self, CamFocusState state, CamAfReason reason)
{
  if (self->state == state && self->reason == reason)
    return;
  self->state = state;
  self->reason = reason;
  g_signal_emit (self, signals[SIG_STATE], 0, (int) state, (int) reason);
}

/* the autofocus libcamera runs for the mode: AUTO searches by itself (continuous, held still while recording),
 * TAP when asked, MANUAL puts the lens at the position */
static void
apply_mode (CamFocus *self)
{
  g_debug ("focus: mode %d on %s (lens %d, streaming %d)", self->mode, self->camera_id, self->has_lens, self->streaming);
  if (!self->has_lens || !self->streaming || !src_has (self, "af-mode"))
    return;
  switch (self->mode)
    {
    case CAM_FOCUS_AUTO:
      g_object_set (self->src, "af-mode", self->hold ? AF_MODE_AUTO : AF_MODE_CONTINUOUS, NULL);
      break;
    case CAM_FOCUS_TAP:
      g_object_set (self->src, "af-mode", AF_MODE_AUTO, "af-metering", AF_METERING_AUTO, "af-trigger", AF_TRIGGER_START,
                    NULL);
      break;
    case CAM_FOCUS_MANUAL:
      g_object_set (self->src, "af-mode", AF_MODE_MANUAL, "lens-position",
                    (float) (self->manual * LENS_MAX_DIOPTRES), NULL);
      set_state (self, CAM_FOCUS_IDLE, CAM_AF_REASON_NONE);
      break;
    }
}

gboolean
cam_focus_has_lens (CamFocus *self, const char *camera_id)
{
  g_autofree char *dt_root = g_settings_get_string (self->settings, "af-dt-root");
  const char *relative;
  g_autofree char *path = NULL;

  if (!camera_id)
    return FALSE;
  /* libcamera's id of a camera is its devicetree path; a lens actuator is a "lens-focus" phandle of the sensor */
  relative = g_str_has_prefix (camera_id, "/base/") ? camera_id + strlen ("/base/") : camera_id;
  while (*relative == '/')
    relative++;
  path = g_build_filename (dt_root, relative, "lens-focus", NULL);
  return g_file_test (path, G_FILE_TEST_EXISTS);
}

void
cam_focus_set_camera (CamFocus *self, const char *camera_id)
{
  gboolean had = self->has_lens;

  if (!g_strcmp0 (self->camera_id, camera_id))
    return;
  g_free (self->camera_id);
  self->camera_id = g_strdup (camera_id);
  g_atomic_int_set (&self->has_lens, cam_focus_has_lens (self, camera_id));
  set_state (self, CAM_FOCUS_IDLE, CAM_AF_REASON_NONE);
  if (had != self->has_lens)
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_AVAILABLE]);
}

void
cam_focus_streaming (CamFocus *self, gboolean streaming)
{
  self->streaming = streaming;
  g_atomic_int_set (&self->af_state, -1);
  if (streaming)
    apply_mode (self);
  else
    set_state (self, CAM_FOCUS_IDLE, CAM_AF_REASON_NONE);
}

typedef struct {
  CamFocus *self;
  int       af_state;
} Note;

static gboolean
on_af_state (gpointer data)
{
  Note *note = data;
  CamFocus *self = note->self;

  g_debug ("focus: AfState %d", note->af_state);
  if (self->streaming && self->has_lens && self->mode != CAM_FOCUS_MANUAL)
    switch (note->af_state)
      {
      case AF_STATE_SCANNING:
        set_state (self, CAM_FOCUS_SEARCHING, CAM_AF_REASON_NONE);
        break;
      case AF_STATE_FOCUSED:
        set_state (self, CAM_FOCUS_FOCUSED, CAM_AF_REASON_NONE);
        break;
      case AF_STATE_FAILED:
        set_state (self, CAM_FOCUS_FAILED, CAM_AF_REASON_LOW_CONTRAST);
        break;
      default:
        set_state (self, CAM_FOCUS_IDLE, CAM_AF_REASON_NONE);
        break;
      }
  g_object_unref (self);
  g_free (note);
  return G_SOURCE_REMOVE;
}

/* each frame, on the streaming thread: libcamerasrc has merged the frame's metadata, AfState included; a change goes to
 * the main loop at its default priority, as the pipeline's notes (an idle one waited behind every redraw: a photo
 * waits for the focus) */
void
cam_focus_frame (CamFocus *self, G_GNUC_UNUSED GstBuffer *buffer, G_GNUC_UNUSED GstPad *pad)
{
  int af_state = -1;
  Note *note;

  if (!g_atomic_int_get (&self->has_lens) || !src_has (self, "af-state"))
    return;
  g_object_get (self->src, "af-state", &af_state, NULL);
  if (af_state < 0 || g_atomic_int_get (&self->af_state) == af_state)
    return;
  g_atomic_int_set (&self->af_state, af_state);
  note = g_new0 (Note, 1);
  note->self = g_object_ref (self);
  note->af_state = af_state;
  g_main_context_invoke (NULL, on_af_state, note);
}

gboolean
cam_focus_available (CamFocus *self)
{
  return self->has_lens;
}

void
cam_focus_set_mode (CamFocus *self, CamFocusMode mode)
{
  if (self->mode == mode)
    return;
  self->mode = mode;
  apply_mode (self);
}

CamFocusMode
cam_focus_get_mode (CamFocus *self)
{
  return self->mode;
}

/* a search on the region around (x, y), fractions of the frame: AfWindows is in the coordinates of the sensor crop the
 * frame shows (ScalerCrop of the metadata) */
void
cam_focus_at (CamFocus *self, double x, double y)
{
  g_auto(GValue) windows = G_VALUE_INIT, rect = G_VALUE_INIT, crop = G_VALUE_INIT;
  int c[4] = { 0, 0, 0, 0 };

  if (!self->has_lens || !self->streaming || self->mode == CAM_FOCUS_MANUAL || !src_has (self, "af-windows"))
    return;
  g_value_init (&crop, GST_TYPE_ARRAY);
  if (src_has (self, "scaler-crop"))
    g_object_get_property (G_OBJECT (self->src), "scaler-crop", &crop);
  for (guint i = 0; i < 4 && i < gst_value_array_get_size (&crop); i++)
    c[i] = g_value_get_int (gst_value_array_get_value (&crop, i));
  if (c[2] <= 0 || c[3] <= 0)
    return;

  g_value_init (&windows, GST_TYPE_ARRAY);
  g_value_init (&rect, GST_TYPE_ARRAY);
  int w = c[2] * TAP_REGION, h = c[3] * TAP_REGION;
  int values[4] = { c[0] + CLAMP ((int) (x * c[2]) - w / 2, 0, c[2] - w), c[1] + CLAMP ((int) (y * c[3]) - h / 2, 0, c[3] - h),
                    w, h };
  for (guint i = 0; i < 4; i++)
    {
      g_auto(GValue) v = G_VALUE_INIT;

      g_value_init (&v, G_TYPE_INT);
      g_value_set_int (&v, values[i]);
      gst_value_array_append_value (&rect, &v);
    }
  gst_value_array_append_value (&windows, &rect);
  g_object_set_property (G_OBJECT (self->src), "af-windows", &windows);
  g_object_set (self->src, "af-metering", AF_METERING_WINDOWS, "af-trigger", AF_TRIGGER_START, NULL);
  set_state (self, CAM_FOCUS_SEARCHING, CAM_AF_REASON_NONE);
}

void
cam_focus_set_position (CamFocus *self, double fraction)
{
  self->manual = CLAMP (fraction, 0.0, 1.0);
  if (self->mode == CAM_FOCUS_MANUAL && self->has_lens && self->streaming && src_has (self, "lens-position"))
    g_object_set (self->src, "lens-position", (float) (self->manual * LENS_MAX_DIOPTRES), NULL);
}

double
cam_focus_get_position (CamFocus *self)
{
  return self->manual;
}

CamFocusState
cam_focus_get_state (CamFocus *self)
{
  return self->state;
}

CamAfReason
cam_focus_get_reason (CamFocus *self)
{
  return self->reason;
}

gboolean
cam_focus_busy (CamFocus *self)
{
  return self->state == CAM_FOCUS_SEARCHING;
}

void
cam_focus_set_hold (CamFocus *self, gboolean hold)
{
  if (self->hold == hold)
    return;
  self->hold = hold;
  if (self->mode == CAM_FOCUS_AUTO)
    apply_mode (self);
}

static void
cam_focus_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  if (id == PROP_AVAILABLE)
    g_value_set_boolean (value, cam_focus_available (CAM_FOCUS (object)));
  else
    G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
}

static void
cam_focus_dispose (GObject *object)
{
  CamFocus *self = CAM_FOCUS (object);

  g_clear_object (&self->src);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (cam_focus_parent_class)->dispose (object);
}

static void
cam_focus_finalize (GObject *object)
{
  g_free (CAM_FOCUS (object)->camera_id);
  G_OBJECT_CLASS (cam_focus_parent_class)->finalize (object);
}

static void
cam_focus_class_init (CamFocusClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);

  object_class->get_property = cam_focus_get_property;
  object_class->dispose = cam_focus_dispose;
  object_class->finalize = cam_focus_finalize;
  props[PROP_AVAILABLE] = g_param_spec_boolean ("available", NULL, NULL, FALSE, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_properties (object_class, N_PROPS, props);
  signals[SIG_STATE] = g_signal_new ("state-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
}

static void
cam_focus_init (CamFocus *self)
{
  self->mode = CAM_FOCUS_AUTO;
  self->manual = 0.5;
  self->af_state = -1;
}
