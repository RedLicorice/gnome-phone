/* live-photo: the photo path of neo-camera on the real camera, without the window (the app streams only while its
 * window has the focus, which a headless test compositor never gives). It opens CAMERA_ID at the stream's size,
 * waits for the autofocus (AUTO: libcamera's continuous mode), saves the stream's frame and then a still at the
 * camera's biggest size, taps the focus on the upper left of the frame, and logs the times: first frame, focus,
 * shutter to still, the preview back, tap to focus.
 *
 *   live-photo CAMERA_ID OUT_DIR [high-res]
 *
 * The still is the app's: on a high-resolution sensor (cam_camera_high_res_mp) the binned size, the full one with
 * high-res (whatever the light: the app's light check is not here; the gain at the shutter is logged).
 *
 * Run it on the phone as the desktop user with a Wayland display (the viewfinder's sink needs one, e.g. a headless
 * phoc) and the schema (GSETTINGS_SCHEMA_DIR); photos are written to OUT_DIR, never the gallery. */
#include "cam-constants.h"
#include "cam-devices.h"
#include "cam-focus.h"
#include "cam-photo.h"
#include "cam-pipeline.h"

#include <gst/video/video.h>
#include <gtk/gtk.h>

#define FOCUS_WAIT_MS 6000
#define EXPOSURE_WAIT_MS 1500  /* without a lens: the time the exposure takes to settle from the first frame */

typedef enum { STEP_OPEN, STEP_FOCUS, STEP_PREVIEW, STEP_STILL, STEP_TAP, STEP_DONE } Step;

static struct {
  GMainLoop   *loop;
  CamPipeline *pipeline;
  CamFocus    *focus;
  CamCamera   *camera;
  const char  *out;
  Step         step;
  gint64       t0, t_step;
  guint        timer;
  int          pending;
  int          w, h;
  gboolean     high_res;
} T;

static double
ms_since (gint64 t)
{
  return (g_get_monotonic_time () - t) / 1000.0;
}

static void next (void);

static gboolean
on_quit (gpointer data)
{
  if (T.pending > 0)
    return G_SOURCE_CONTINUE;
  g_main_loop_quit (T.loop);
  return G_SOURCE_REMOVE;
}

static void
on_saved (GObject *object, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autofree char *path = cam_photo_save_finish (result, &error);

  g_print ("saved %s%s%s\n", path ? path : "nothing", error ? ": " : "", error ? error->message : "");
  T.pending--;
}

static void
save (GstSample *frame, const char *name)
{
  CamPhoto *photo = g_new0 (CamPhoto, 1);
  GstVideoInfo info;

  gst_video_info_from_caps (&info, gst_sample_get_caps (frame));
  g_print ("%s: %dx%d\n", name, GST_VIDEO_INFO_WIDTH (&info), GST_VIDEO_INFO_HEIGHT (&info));
  photo->frame = frame;
  photo->time = g_date_time_new_now_local ();
  photo->zoom = 1;
  photo->path = g_strdup_printf ("%s/%s.jpg", T.out, name);
  T.pending++;
  cam_photo_save_async (photo, NULL, on_saved, NULL);
}

static void
on_preview (GstSample *frame, gpointer data)
{
  if (frame)
    save (frame, "preview");
  next ();
}

static void
on_still (GstSample *frame, gpointer data)
{
  g_print ("shutter to still in the callback: %.0f ms\n", ms_since (T.t_step));
  if (frame)
    save (frame, "still");
  next ();
}

static void
on_exposed (gpointer data)
{
  T.timer = 0;
  next ();
}

static gboolean
on_timeout (gpointer data)
{
  T.timer = 0;
  g_print ("%s: no result within %d ms\n", T.step == STEP_FOCUS ? "focus" : "tap", FOCUS_WAIT_MS);
  next ();
  return G_SOURCE_REMOVE;
}

static void
on_focus_state (CamFocus *focus, int state, int reason, gpointer data)
{
  static const char *const names[] = { "idle", "searching", "focused", "failed" };

  g_print ("focus %s after %.0f ms\n", names[CLAMP (state, 0, 3)], ms_since (T.t_step));
  if ((T.step == STEP_FOCUS || T.step == STEP_TAP) && (state == CAM_FOCUS_FOCUSED || state == CAM_FOCUS_FAILED))
    {
      g_clear_handle_id (&T.timer, g_source_remove);
      next ();
    }
}

static void
next (void)
{
  int w, h;

  T.step++;
  T.t_step = g_get_monotonic_time ();
  switch (T.step)
    {
    case STEP_FOCUS:
      if (!cam_focus_available (T.focus))
        {
          g_print ("no lens: no autofocus, the exposure settles for %d ms\n", EXPOSURE_WAIT_MS);
          T.timer = g_timeout_add_once (EXPOSURE_WAIT_MS, on_exposed, NULL);
          break;
        }
      T.timer = g_timeout_add (FOCUS_WAIT_MS, on_timeout, NULL);
      cam_focus_set_mode (T.focus, CAM_FOCUS_AUTO);
      break;
    case STEP_PREVIEW:
      cam_pipeline_grab (T.pipeline, on_preview, NULL);
      break;
    case STEP_STILL:
      {
        int full_w = G_MAXINT, full_h = G_MAXINT;

        if (!T.high_res && cam_camera_high_res_mp (T.camera, &full_w, &full_h) > 0)
          full_w /= 2, full_h /= 2;
        if (!cam_camera_biggest_size_within (T.camera, 4, 3, full_w, full_h, &w, &h))
          w = h = 0;
      }
      g_print ("still: %dx%d asked, gain %.1f\n", w, h, cam_pipeline_scene_gain (T.pipeline));
      cam_pipeline_grab_still (T.pipeline, w, h, on_still, NULL);
      break;
    case STEP_TAP:
      if (!cam_focus_available (T.focus))
        {
          next ();
          return;
        }
      T.timer = g_timeout_add (FOCUS_WAIT_MS, on_timeout, NULL);
      cam_focus_at (T.focus, 0.25, 0.25);
      break;
    case STEP_DONE:
      /* the camera closes while the loop runs (the viewfinder's sink needs it), then the saves finish */
      cam_pipeline_stop (T.pipeline);
      g_timeout_add (1500, on_quit, NULL);
      break;
    default:
      break;
    }
}

static void
on_streaming (CamPipeline *pipeline, gpointer data)
{
  if (T.step != STEP_OPEN)
    return;
  g_print ("first frame after %.0f ms\n", ms_since (T.t0));
  next ();
}

static gboolean
on_start (gpointer data)
{
  T.t0 = g_get_monotonic_time ();
  cam_pipeline_start (T.pipeline, T.camera->id, T.w, T.h);
  return G_SOURCE_REMOVE;
}

static void
on_error (CamPipeline *pipeline, int kind, const char *text, gpointer data)
{
  g_printerr ("camera error %d: %s\n", kind, text);
  if (kind != CAM_PIPELINE_ERROR_RECOVERABLE)
    g_main_loop_quit (T.loop);
}

int
main (int argc, char **argv)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GSettings) settings = NULL;
  g_autoptr(GPtrArray) cameras = NULL;
  int w, h;

  if (argc < 3 || argc > 4 || (argc == 4 && !g_str_equal (argv[3], "high-res")))
    {
      g_printerr ("usage: live-photo CAMERA_ID OUT_DIR [high-res]\n");
      return 2;
    }
  gtk_init ();
  gst_init (&argc, &argv);
  T.out = argv[2];
  T.high_res = argc == 4;
  cameras = cam_devices_enumerate ();
  for (guint i = 0; cameras && i < cameras->len; i++)
    if (g_str_equal (((CamCamera *) cameras->pdata[i])->id, argv[1]))
      T.camera = cameras->pdata[i];
  if (!T.camera)
    {
      g_printerr ("no camera %s\n", argv[1]);
      return 1;
    }
  if (!(T.pipeline = cam_pipeline_new (&error)))
    {
      g_printerr ("%s\n", error->message);
      return 1;
    }
  /* the viewfinder as in the app: its paintable in a picture of a window (gtk4paintablesink works with GTK's GL
   * context; the window need not have the focus) */
  GtkWidget *window = gtk_window_new ();
  gtk_window_set_child (GTK_WINDOW (window), gtk_picture_new_for_paintable (cam_pipeline_get_paintable (T.pipeline)));
  gtk_window_present (GTK_WINDOW (window));
  settings = g_settings_new ("de.yesman.Camera");
  T.focus = cam_focus_new (settings);
  cam_pipeline_set_focus (T.pipeline, T.focus);
  g_signal_connect (T.focus, "state-changed", G_CALLBACK (on_focus_state), NULL);
  g_signal_connect (T.pipeline, "streaming", G_CALLBACK (on_streaming), NULL);
  g_signal_connect (T.pipeline, "error", G_CALLBACK (on_error), NULL);
  if (!cam_camera_pick_size (T.camera, 4, 3, CAM_STREAM_TARGET_PIXELS, &w, &h))
    return 1;
  g_print ("stream %dx%d\n", w, h);
  T.loop = g_main_loop_new (NULL, FALSE);
  T.w = w;
  T.h = h;
  /* from the running loop, as in the app: the viewfinder's sink hands work to the main context, which must be
   * owned by this thread by then */
  g_idle_add (on_start, NULL);
  g_main_loop_run (T.loop);
  return 0;
}
