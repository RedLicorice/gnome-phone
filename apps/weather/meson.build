project('neo-weather', 'c', version: '0.1', default_options: ['warning_level=2', 'c_std=gnu11'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-weather.mo
subdir('po')
add_project_arguments('-DGETTEXT_PACKAGE="neo-weather"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')
deps = [dependency('gtk4', version: '>= 4.14'), dependency('neo-1'), dependency('spongy-gtk-1'),
        dependency('json-glib-1.0'), meson.get_compiler('c').find_library('m')]
resources = gnome.compile_resources('wx-resources', 'src/neo-weather.gresource.xml', source_dir: ['src', 'data'])

executable('neo-weather', 'src/main.c', resources, dependencies: deps, install: true)
i18n.merge_file(input: 'data/de.yesman.NeoWeather.desktop.in', output: 'de.yesman.NeoWeather.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: get_option('datadir') / 'applications')
install_data('data/de.yesman.NeoWeather.svg', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
