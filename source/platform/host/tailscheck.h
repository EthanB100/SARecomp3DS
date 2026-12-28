#pragma once
/* Host only: SA_TAILS_LISTS and SA_TAILS_CHECK (tailscheck.c). */
#include "core/video/ta.h"

int tails_check_open(void);     /* after the render hooks are set; 0: a file cannot be written */
int tails_check_next(void (*h)(const PvrFrame *f)); /* the render hook behind the lists' own; 0: no lists are written */
int tails_check_close(void);    /* at the end; not 0: something was wrong */
