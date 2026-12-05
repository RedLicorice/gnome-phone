project('neo-voice', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-sign-compare',
                      # the app's catalog (po/), installed as neo-voice.mo
                      '-DGETTEXT_PACKAGE="neo-voice"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-voice.mo
subdir('po')
gtk = dependency('gtk4', version: '>= 4.14')
cc = meson.get_compiler('c')
datadir = get_option('prefix') / get_option('datadir')
resources = gnome.compile_resources('neo-voice-resources', 'src/neo-voice.gresource.xml', source_dir: 'src')

# the texts of the ui file, translated (common/minerva-texts.h)
json = dependency('json-glib-1.0')
texts = static_library('texts', '../../common/minerva-texts.c', dependencies: [json])
executable('neo-voice',
  'src/nv-main.c', 'src/nv-window.c', 'src/nv-store.c', 'src/nv-wave.c', resources,
  link_with: texts, include_directories: include_directories('../../common'),
  install: true,
  dependencies: [gtk, dependency('gio-unix-2.0'), json, dependency('neo-1'),
                 cc.find_library('m')])

i18n.merge_file(input: 'data/de.yesman.NeoVoice.desktop.in', output: 'de.yesman.NeoVoice.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/de.yesman.NeoVoice.svg', install_dir: datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)
