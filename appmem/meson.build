# gp-appmem: the memory of the apps in recents, read in a process of its own (the extension's recents.js runs it)
appmem = executable('gp-appmem', 'gp-appmem.c', dependencies: [dependency('json-glib-1.0')], install: true,
                    install_dir: get_option('libexecdir'))
# this test's own shell is an app: its process tree gets a figure; a key that is no process, and an Android app that is
# not running, get none
test('appmem', find_program('sh'), args: [files('test-appmem.sh'), appmem])
