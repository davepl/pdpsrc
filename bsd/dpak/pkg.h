/* Keep linker symbols distinct on the PDP-11. */
#define pkg_install pinst
#define pkg_remove premove
#define pkg_list plist
#define pkg_files pfiles
#define pkg_version pvers
#define pkg_verify pverify
#define pkg_deps pdeps
#define pkg_lock plock
#define pkg_names pnames
extern int pinst(), premove(), plist(), pfiles(), pvers(), pverify();
extern int pdeps(), plock(), pnames();
extern int pmanual(), pconfig();
extern int isglob(), pmatch(), rmset();
