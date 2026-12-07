/* NOT ORIGINAL - thug2_sdk_check: the SDK's cryptographic random source (gsiSecureRandom32). See sdk_check.h. */
#include "sdk_check.h"

#include "common/gsCommon.h"

void sdk_check_random(SdkCheckFn check)
{
    enum { kDraws = 4096 };
    static unsigned int seen[kDraws];
    unsigned int or_bits = 0, and_bits = 0xFFFFFFFFu;
    int i, j, repeats = 0;
    for (i = 0; i < kDraws; ++i) {
        seen[i] = gsiSecureRandom32();
        or_bits |= seen[i];
        and_bits &= seen[i];
    }
    for (i = 0; i < kDraws; ++i)
        for (j = i + 1; j < kDraws; ++j)
            if (seen[i] == seen[j])
                ++repeats;
    check(or_bits == 0xFFFFFFFFu && and_bits == 0, "RT-C-20: gsiSecureRandom32 sets and clears every one of its 32 bits");
    check(repeats <= 1, "RT-C-20: 4096 draws of gsiSecureRandom32 don't repeat");
}
