project('neo-remote', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-sign-compare',
                      # the app's catalog (po/), installed as neo-remote.mo
                      '-DGETTEXT_PACKAGE="neo-remote"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-remote.mo
subdir('po')
datadir = get_option('prefix') / get_option('datadir')
resources = gnome.compile_resources('neo-remote-resources', 'src/neo-remote.gresource.xml', source_dir: 'src')

# the texts of ui.json, translated (common/minerva-texts.h)
json = dependency('json-glib-1.0')
texts = static_library('texts', '../../common/minerva-texts.c', dependencies: [json])
executable('neo-remote', 'src/nr-main.c', 'src/nr-ir.c', 'src/nr-window.c', resources,
  link_with: texts, include_directories: include_directories('../../common'),
  install: true,
  dependencies: [dependency('gtk4', version: '>= 4.14'), json, dependency('neo-1')])

i18n.merge_file(input: 'data/de.yesman.NeoRemote.desktop.in', output: 'de.yesman.NeoRemote.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/de.yesman.NeoRemote.svg', install_dir: datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)
