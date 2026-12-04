#include <tcl.h>
extern int Ttrie_Init(Tcl_Interp *interp);
static int initialize(Tcl_Interp *interp) {
    return Tcl_Init(interp);
}
int main(int argc, char **argv) {
    TclZipfs_AppHook(&argc, &argv);
    Tcl_StaticLibrary(NULL, "Ttrie", Ttrie_Init, NULL);
    Tcl_Main(argc, argv, initialize);
    return 0;
}
