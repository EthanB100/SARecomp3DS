/* The called forms of the matrix library's short routines (whole.h WholeCalled): the text of matrix_leaf.c once more, as
 * ordinary C functions.
 *
 * matrix_leaf.c's forms are blocks. The 3DS build compiles that file with the generated code's register flags, and a block
 * ends in a jump to the block at the return address. A whole function calls a native in the middle of its own work: it wants a
 * function that keeps r4-r11, gets the slice in a register and gives it back. So this file has the ordinary flags, and the
 * macros ML_FORM to ML_END mean the called form here. The gates, the arithmetic and the words that are written are the same
 * text; tests/matrix_leaf_check.c compares the two on forged calls.
 *
 * A form that refuses has written nothing. The general way (whole.c whole_out) then runs the block, which refuses too and hands
 * the call to matrix_native.c. The one that ends in two places is the push of the sphere query's loop: see push_loop. */
#include "core/whole.h"
#if WHOLE_BUILT
#define ML_CALLED 1
#include "core/natives/matrix_leaf.c"
#endif
