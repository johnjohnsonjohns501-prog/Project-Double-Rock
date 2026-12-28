#include "aot_image_api.hpp"

#define double_rock_aot_code_begin double_rock_mm10_aot_code_begin
#define double_rock_aot_code_end double_rock_mm10_aot_code_end
#if DR_COOP
#include "../build/mm10-v19-aot/aot_blocks.hpp"
#else
#include "../build/mm10-aot/aot_blocks.hpp"
#endif
#undef double_rock_aot_code_begin
#undef double_rock_aot_code_end

namespace double_rock {
namespace generated {

const AotImage& Mm10AotImage() noexcept {
    static const AotImage image = {
        aot::double_rock_mm10_aot_code_begin,
        aot::double_rock_mm10_aot_code_end,
        aot::kBlocks,
        sizeof(aot::kBlocks) / sizeof(aot::kBlocks[0]),
        aot::kCodeSize,
        aot::kDolFingerprint,
        aot::kEntryPoint,
        aot::kLinked,
        aot::kNoLink,
        sizeof(aot::kNoLink) / sizeof(aot::kNoLink[0])
    };
    return image;
}

} // namespace generated
} // namespace double_rock
