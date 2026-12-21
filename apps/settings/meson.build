project('neo-settings', 'c', version: '0.2', default_options: ['warning_level=2', 'c_std=gnu11'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')
# the Minerva programs' directory (meson.options): where minerva-config and the programs beside it are run from
add_project_arguments('-DMINERVA_BIN_DIR="@0@"'.format(get_option('minerva-bin-dir')), language: 'c')
add_project_arguments('-DNS_VERSION="@0@"'.format(meson.project_version()), language: 'c')
# the keyring helper the pattern dialog runs, where this project installs it
add_project_arguments('-DNS_REKEY="@0@"'.format(get_option('prefix') / get_option('libexecdir') / 'neo-keyring-rekey'),
                      language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# the translations (po/LINGUAS), installed as neo-settings.mo
subdir('po')
add_project_arguments('-DGETTEXT_PACKAGE="neo-settings"',
                      '-DCONF_TEXT_DOMAIN="minerva-config"',   # messaging.conf's texts (messaging's sms-provider.c)
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DMINERVA_LANGUAGE="@0@"'.format(get_option('minerva-language')), language: 'c')
cc = meson.get_compiler('c')
deps = [dependency('gtk4', version: '>= 4.14'), dependency('libadwaita-1', version: '>= 1.7'),   # AdwWrapBox
        dependency('json-glib-1.0'), dependency('goa-backend-1.0'), dependency('gio-unix-2.0'), dependency('gmodule-2.0'),
        dependency('libnm'), dependency('libsystemd'), dependency('libdrm'), dependency('libpulse-mainloop-glib'),
        # the pattern dialog checks the current password the way the lock screen does
        cc.find_library('pam'), cc.find_library('m', required: false)]
# the lists scroll the way the launcher's drawer does (gnome-phone's libspongy), where it is installed
spongy = dependency('spongy-gtk-1', required: false)
if spongy.found()
  deps += spongy
  add_project_arguments('-DHAVE_SPONGY', language: 'c')
endif
# the Avatar page's live preview draws with Minerva's face library (loaded at run time), where its headers are
if cc.has_header('minerva-face/face-engine.h')
  add_project_arguments('-DHAVE_MINERVA_FACE', language: 'c')
endif
resources = gnome.compile_resources('ns-resources', 'src/neo-settings.gresource.xml', source_dir: 'src')

executable('neo-settings',
  'src/main.c', 'src/ns-ui.c', 'src/ns-pages.c', 'src/ns-wallpaper.c', 'src/ns-net.c', 'src/ns-bt.c',
  'src/ns-sound.c', 'src/ns-apps.c', 'src/ns-shell.c', 'src/ns-fprint.c', 'src/ns-pattern.c', 'src/ns-pattern-pad.c', 'src/ns-privacy.c', 'src/ns-system.c', 'src/ns-look.c', 'src/ns-theme.c', 'src/ns-gsettings.c',
  'src/ns-minerva.c', 'src/ns-model-picker.c', 'src/ns-avatar.c', 'src/ns-avatar-preview.c', 'src/ns-voice-enroll.c', 'src/ns-backup.c', 'src/ns-developer.c', 'src/ns-prompt.c', 'src/ns-events.c', 'src/ns-federation.c', 'src/ns-provider.c', 'src/ns-mc.c', 'src/ns-charge.c', 'src/ns-apikeys.c', 'src/ns-setup.c', 'src/ns-account.c', 'src/ns-ssh.c', 'src/ns-cockpit.c', 'src/ns-perm.c', 'src/ns-agents.c', 'src/ns-language.c', 'src/ns-service.c',
  # the node's assistant ({assistant} in a text), read the way Messaging reads it: its sources, not a copy
  '../messaging/src/msg-assistant.c', '../messaging/src/sms-provider.c', '../../common/minerva-layers.c',
  # a chat's contact opens in the Contacts app through its actions, with the Dialer's helpers (libneo: their snackbar)
  '../dialer/src/contacts-app.c', '../dialer/src/app-action.c',
  resources,
  # src: ns-mc.h, which Messaging's provider registry includes too
  include_directories: include_directories('src', '../messaging/src', '../../common', '../dialer/src'),
  c_args: ['-DASSISTANT_FILE="@0@"'.format(get_option('assistant-file')),
           '-DMINERVA_LAYERS_FILE="@0@"'.format(get_option('layers-file'))],
  dependencies: deps + [dependency('neo-1')],
  install: true)
install_data('data/de.yesman.NeoSettings.desktop', install_dir: get_option('datadir') / 'applications')
install_data('data/de.yesman.NeoSettings.svg', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
install_data('data/de.yesman.NeoSettings.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
# the keyring helper the pattern dialog runs as a program of its own (see its header)
executable('neo-keyring-rekey', 'src/neo-keyring-rekey.c', dependencies: dependency('gio-2.0'), install: true,
           install_dir: get_option('libexecdir'))
# D-Bus activation (DBusActivatable=true): whatever opens a page through GApplication's "launch-panel" action,
# GNOME's way of opening a Settings panel, starts the app when it is not running
service = configuration_data()
service.set('bindir', get_option('prefix') / get_option('bindir'))
configure_file(input: 'data/de.yesman.NeoSettings.service.in', output: 'de.yesman.NeoSettings.service',
               configuration: service, install_dir: get_option('datadir') / 'dbus-1' / 'services')
gnome.post_install(glib_compile_schemas: true)
# the system language's state (ns-language.c), without a display
test('language', executable('test-language', 'tests/test-language.c', 'src/ns-language.c',
                            include_directories: include_directories('src'),
                            dependencies: [dependency('gio-unix-2.0'), dependency('json-glib-1.0')]))
# the model picker's marks: the providers' (neo-provider-<id>-symbolic, data/icons/README) and the capabilities'
install_subdir('data/icons', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'actions',
               strip_directory: true, exclude_files: ['README'])
# the session's side of the theme: the theme and its fonts applied to the system from login and live (ns-theme.h)
executable('neo-look-follow', 'src/neo-look-follow.c', 'src/ns-theme.c', 'src/ns-gsettings.c',
           include_directories: include_directories('src'),
           dependencies: [dependency('gio-unix-2.0'), dependency('neo-1')], install: true,
           install_dir: get_option('libexecdir'))
follow = configuration_data()
follow.set('libexecdir', get_option('prefix') / get_option('libexecdir'))
configure_file(input: 'data/neo-look-follow.service.in', output: 'neo-look-follow.service',
               configuration: follow, install_dir: get_option('prefix') / 'lib' / 'systemd' / 'user')
