// The MIT License (MIT)
// Copyright (c) 2026 Fraser Heavy Software
// This test case is part of the Onramp compiler project.

int main(void) {
    int i = 0;
    if (i != 0) return 1;

    #define IXX
    #include "include-ixx.h"
    if (i != 0) return 2;

    #include "include-ixx.h"
    if (i != 0) return 3;

    #undef IXX
    #include "include-ixx.h"
    if (i != 1) return 4;

    #include "include-ixx.h"
    if (i != 1) return 5;

    #undef IXX
    #include "include-ixx.h"
    if (i != 2) return 6;

    #include "include-ixx.h"
    if (i != 2) return 7;

    #undef IXX
    #include "include-ixx.h"
    if (i != 3) return 8;

    #include "include-ixx.h"
    if (i != 3) return 9;
}
