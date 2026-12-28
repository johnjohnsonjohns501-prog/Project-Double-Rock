#pragma once

#include "double_rock/translated_blocks.hpp"

#include <cstddef>
#include <cstdint>

namespace double_rock {
namespace generated {

struct AotImage {
    const std::uint8_t* code_begin;
    const std::uint8_t* code_end;
    const ppc::PrecompiledBlockDescriptor* blocks;
    std::size_t block_count;
    std::size_t code_size;
    std::uint64_t dol_fingerprint;
    std::uint32_t entry_point;
    bool linked;
    const std::uint32_t* no_link;
    std::size_t no_link_count;
};

const AotImage& Mm9AotImage() noexcept;
const AotImage& Mm10AotImage() noexcept;

} // namespace generated
} // namespace double_rock
