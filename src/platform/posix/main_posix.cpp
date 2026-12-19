#include "../../runtime/runtime.h"

#include <stdlib.h>

int main(int argc, char** argv) {
#ifdef B360_LIBC_H
    b360_fpu_init();  // doubles rounded to 53 bits, as on a PC (src/exact/b360_libc.h)
#endif
    int code = rt::run(argc, argv);
    // Lua worker threads may still be blocked on channels; exit hard.
    exit(code);
    return code;
}
