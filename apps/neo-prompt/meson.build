project('neo-prompt', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-sign-compare',
                      # the texts files' catalog: the package that ships them (Minerva's minerva-config)
                      '-DCONF_TEXT_DOMAIN="minerva-config"',
                      # the app's own catalog (po/), installed as neo-prompt.mo
                      '-DGETTEXT_PACKAGE="neo-prompt"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-prompt.mo
subdir('po')
gtk = dependency('gtk4', version: '>= 4.14')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
resources = gnome.compile_resources('neo-prompt-resources', 'src/neo-prompt.gresource.xml', source_dir: 'src')

# the configuration layers (Minerva's docs/packaging.md, "Configuration"): Minerva's own reader, vendored
layers = static_library('layers', '../../common/minerva-layers.c', dependencies: [dependency('glib-2.0')],
                        c_args: ['-DMINERVA_LAYERS_FILE="@0@"'.format(get_option('layers-file'))])
# the texts of the data files, translated (common/minerva-texts.h)
json = dependency('json-glib-1.0')
texts = static_library('texts', '../../common/minerva-texts.c', dependencies: [json])
executable('neo-prompt',
  'src/np-main.c', 'src/np-window.c', 'src/np-store.c', 'src/np-editor.c', 'src/np-context.c',
  'src/np-history.c', 'src/np-diff.c', 'src/np-ui.c', resources,
  link_with: [layers, texts], include_directories: include_directories('../../common'),
  install: true,
  dependencies: [gtk, json, dependency('neo-1')])

conf_texts_mo = custom_target('conf-texts-mo', input: 'tests/conf-texts-it.po', output: 'conf-texts-it.mo',
                              command: [find_program('msgfmt'), '-o', '@OUTPUT@', '@INPUT@'])
test('texts', executable('test-texts', 'tests/test-texts.c', link_with: texts,
                          include_directories: include_directories('../../common'), dependencies: [json]),
     env: ['CONF_TEXTS_MO=' + conf_texts_mo.full_path()], depends: conf_texts_mo)

# D-Bus activation (DBusActivatable=true): Settings' editor rows and the Contacts card open a document through
# GApplication's Open even when the app is not running
service = configuration_data()
service.set('bindir', bindir)
configure_file(input: 'data/de.yesman.NeoPrompt.service.in', output: 'de.yesman.NeoPrompt.service',
               configuration: service, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/de.yesman.NeoPrompt.desktop.in', output: 'de.yesman.NeoPrompt.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/de.yesman.NeoPrompt.svg', install_dir: datadir / 'icons' / 'hicolor' / 'scalable' / 'apps')
gnome.post_install (gtk_update_icon_cache: true, update_desktop_database: true)
