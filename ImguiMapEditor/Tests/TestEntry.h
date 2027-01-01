#pragma once

#include "TmeTestSourceDirs.h"

#if defined(TME_STANDALONE_TEST_EXE)
#define TME_TEST_MAIN(Name) int main()
#else
#define TME_TEST_MAIN(Name) int tme_test_##Name##_main()
#endif
