#ifndef VIVIDMATCH_FAST_FINGERPRINT_HPP
#define VIVIDMATCH_FAST_FINGERPRINT_HPP

// The compact signature used by fast mode: each of the 4 groups folds four
// blocks by majority vote, for 256 bits total. It is only a prefilter; two
// fingerprints that fail it are skipped, which trades missed matches for speed.

#include "visual_fingerprint.hpp"

#include <array>
#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace vividmatch {

static_assert(kBlockCount == 16, "fast signature assumes four groups of four blocks");

using FastSignature = std::array<std::uint64_t, 4>;

inline int popcount64(std::uint64_t value)
{
#if defined(_MSC_VER)
    return static_cast<int>(__popcnt64(value));
#else
    return __builtin_popcountll(value);
#endif
}

inline FastSignature makeFastSignature(const Fingerprint& fingerprint)
{
    FastSignature signature{};
    for (int group = 0; group < 4; ++group) {
        std::uint64_t value = 0;
        for (int bit = 0; bit < kHashBits; ++bit) {
            int votes = 0;
            for (int k = 0; k < 4; ++k) {
                const std::uint64_t block =
                    fingerprint.blocks[static_cast<std::size_t>(group * 4 + k)];
                if (((block >> bit) & 1ULL) != 0ULL) {
                    ++votes;
                }
            }
            if (votes >= 2) {
                value |= std::uint64_t{1} << bit;
            }
        }
        signature[static_cast<std::size_t>(group)] = value;
    }
    return signature;
}

inline double fastSignatureSimilarity(const FastSignature& left,
                                      const FastSignature& right)
{
    int same = 0;
    for (std::size_t i = 0; i < left.size(); ++i) {
        same += kHashBits - popcount64(left[i] ^ right[i]);
    }
    return static_cast<double>(same) / (kHashBits * left.size());
}

} // namespace vividmatch

#endif // VIVIDMATCH_FAST_FINGERPRINT_HPP
