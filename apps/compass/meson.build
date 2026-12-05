project('neo-compass', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')

i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-compass.mo
subdir('po')
add_project_arguments('-DGETTEXT_PACKAGE="neo-compass"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

deps = [dependency('gtk4', version: '>= 4.14'), dependency('libadwaita-1', version: '>= 1.5'),
        meson.get_compiler('c').find_library('m')]

executable('neo-compass', 'main.c', dependencies: deps, install: true)
i18n.merge_file(input: 'data/de.yesman.Compass.desktop.in', output: 'de.yesman.Compass.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: get_option('datadir') / 'applications')
install_data('data/de.yesman.Compass.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
