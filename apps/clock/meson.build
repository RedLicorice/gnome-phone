project('neo-clock', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-clock.mo
subdir('po')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
# the domain of the service's notifications and of the app
gettext_args = ['-DGETTEXT_PACKAGE="neo-clock"', '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir'))]

# the alarms, the timers and the stopwatch, and their rules: shared by the service, the app and the tests
models = static_library('models', 'src/alarm-model.c', 'src/alarm-engine.c', 'src/timer-model.c',
                        'src/stopwatch-model.c', 'src/elapsed.c', c_args: gettext_args,
                        dependencies: gio)

# the service: alarms, timers and the stopwatch, with the app closed
executable('neo-clock-alarms', 'src/clock-service.c', 'src/alarm-service.c', 'src/timer-service.c',
           'src/stopwatch-service.c', 'src/alarm-klaxon.c', 'src/alarm-notifications.c', 'src/clock-notifier.c',
           'src/phone.c', link_with: models, install: true, c_args: gettext_args,
           dependencies: [gio, m, dependency('gstreamer-1.0'), dependency('libpulse-mainloop-glib')])

# the cities and their time zones (cities-data.h is made by tools/cities.py from DeskClock's cities.xml): the app's
# world clocks, the home clock and the cities picker, and the tests
cities = static_library('cities', 'src/cities.c', dependencies: gio)

# the app: its tabs, and the full-screen ringing alarm and expired timers (neo-clock --ringing)
resources = gnome.compile_resources('clock-resources', 'src/clock.gresource.xml', source_dir: ['src', 'data'])
executable('neo-clock', 'src/clock-main.c', 'src/clock-window.c', 'src/alarm-page.c', 'src/alarm-card.c',
           'src/clock-page.c', 'src/ringing-window.c', 'src/alarms-client.c', 'src/clock-format.c',
           'src/clock-tab.c', 'src/clock-draw.c', 'src/timers-client.c', 'src/stopwatch-client.c',
           'src/timer-page.c', 'src/timer-card.c', 'src/timer-setup.c', 'src/stopwatch-page.c',
           'src/expired-window.c', 'src/clock-navigator.c', 'src/clock-bar.c', 'src/clock-popup-menu.c',
           'src/clock-dialogs.c', 'src/analog-clock.c', 'src/city-picker.c', 'src/settings-page.c',
           'src/volume-slider.c', 'src/ringtone-picker.c', 'src/screensaver.c', resources,
           link_with: [models, cities], install: true,
           c_args: gettext_args,
           dependencies: [gio, m, dependency('gtk4', version: '>= 4.14'), dependency('neo-1'),
                          dependency('spongy-gtk-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/neo-clock-alarms.service.in', output: 'neo-clock-alarms.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
configure_file(input: 'data/de.yesman.Clock.Alarms.service.in', output: 'de.yesman.Clock.Alarms.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
configure_file(input: 'data/de.yesman.Clock.service.in', output: 'de.yesman.Clock.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
foreach desktop : ['de.yesman.Clock.desktop', 'de.yesman.Clock.Ringing.desktop']
  i18n.merge_file(input: 'data/' + desktop + '.in', output: desktop, type: 'desktop', po_dir: 'po',
                  install: true, install_dir: datadir / 'applications')
endforeach
install_data('data/de.yesman.Clock.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/de.yesman.Clock.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
install_data('data/sounds/alarm_expire.ogg', 'data/sounds/timer_expire.ogg', install_dir: datadir / 'neo-clock/sounds')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

foreach name : ['alarm-model', 'alarm-engine', 'timer-model']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', link_with: models, dependencies: gio))
endforeach
test('cities', executable('test-cities', 'tests/test-cities.c', link_with: cities, dependencies: gio))
