# sim-apn: a mobile data profile for every new SIM (sim-apn.c), the APN from mobile-broadband-provider-info's database,
# where its pkg-config file says it is
mbpi = dependency('mobile-broadband-provider-info')
database = mbpi.get_variable(pkgconfig: 'database')

pick = static_library('apn-pick', 'apn-pick.c', dependencies: dependency('glib-2.0'))
executable('sim-apn', 'sim-apn.c', link_with: pick,
           c_args: ['-DPROVIDERS_DATABASE="@0@"'.format(database)],
           dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), dependency('libnm'), dependency('mm-glib')],
           install: true, install_dir: sbindir)

# the order in which an APN is chosen, on a small database of its own
test('apn-pick', executable('test-apn-pick', 'tests/test-apn-pick.c', link_with: pick,
                            dependencies: dependency('glib-2.0')),
     env: ['G_TEST_SRCDIR=' + meson.current_source_dir() / 'tests'])
