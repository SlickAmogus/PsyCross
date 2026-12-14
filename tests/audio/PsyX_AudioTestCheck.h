#ifndef PSYX_AUDIO_TEST_CHECK_H
#define PSYX_AUDIO_TEST_CHECK_H

#include <cstdio>
#include <cstdlib>

/* Always-active check macro for audio unit tests. Unlike <cassert>'s assert(),
 * this stays enabled under Release/RelWithDebInfo (-DNDEBUG) so ctest catches
 * regressions in optimized builds too. */
#define PSYX_TEST_CHECK(cond)                                                 \
    do                                                                        \
    {                                                                         \
        if (!(cond))                                                          \
        {                                                                     \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n",               \
                         __FILE__, __LINE__, #cond);                          \
            std::abort();                                                     \
        }                                                                     \
    } while (0)

#endif /* PSYX_AUDIO_TEST_CHECK_H */
