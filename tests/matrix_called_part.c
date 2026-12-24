/* The called forms of tests/matrix_leaf_check.c: matrix_called.c with the check's planted faults. */
extern int g_plant;
#define ML_PLANT(k) (g_plant == (k))
#include "core/natives/matrix_called.c"
