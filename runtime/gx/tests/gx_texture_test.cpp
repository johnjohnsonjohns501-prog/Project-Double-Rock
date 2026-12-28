#include "double_rock/gx_texture.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace double_rock::gx;

namespace {
unsigned failures = 0u;
void Check(bool ok, const char* message)
{
    if (ok) std::cout << "[PASS] " << message << '\n';
    else { std::cout << "[FAIL] " << message << '\n'; ++failures; }
}
void PutBe16(std::uint8_t* p, std::uint16_t v)
{
    p[0] = static_cast<std::uint8_t>(v >> 8u);
    p[1] = static_cast<std::uint8_t>(v);
}
std::vector<std::uint8_t> Decode(const GxTextureInfo& info,
                                 const std::vector<std::uint8_t>& data,
                                 const std::vector<std::uint8_t>& palette = {},
                                 GxPaletteFormat pf = GxPaletteFormat::RGB565,
                                 GxTextureStatus* result = nullptr)
{
    std::size_t size = static_cast<std::size_t>(info.width) * info.height * 4u;
    std::vector<std::uint8_t> out(size, 0xCDu);
    const auto status = GxTextureDecoder::Decode(
        info, data.data(), data.size(), pf, palette.empty() ? nullptr : palette.data(),
        palette.size() / 2u, out.data(), out.size());
    if (result) *result = status;
    return out;
}
}

int main()
{
    std::size_t encoded = 0u;
    Check(GxTextureDecoder::EncodedSize({8u, 8u, GxTextureFormat::I4}, encoded) && encoded == 32u,
          "I4 encoded tile size is 32 bytes");
    Check(GxTextureDecoder::EncodedSize({8u, 4u, GxTextureFormat::I8}, encoded) && encoded == 32u,
          "I8 encoded tile size is 32 bytes");
    Check(GxTextureDecoder::EncodedSize({4u, 4u, GxTextureFormat::RGBA8}, encoded) && encoded == 64u,
          "RGBA8 encoded tile size is 64 bytes");
    Check(GxTextureDecoder::EncodedSize({9u, 5u, GxTextureFormat::I8}, encoded) && encoded == 128u,
          "partial edge tiles are included in encoded size");
    Check(!GxTextureDecoder::EncodedSize({0u, 4u, GxTextureFormat::I8}, encoded),
          "zero-width texture is rejected");

    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0xF1u;
        auto out = Decode({8u, 8u, GxTextureFormat::I4}, data);
        Check(out[0] == 255u && out[1] == 255u && out[2] == 255u && out[3] == 255u &&
              out[4] == 17u && out[5] == 17u && out[6] == 17u,
              "I4 decodes high nibble then low nibble");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0x7Au;
        auto out = Decode({8u, 4u, GxTextureFormat::I8}, data);
        Check(out[0] == 0x7Au && out[3] == 255u,
              "I8 expands intensity to opaque RGBA");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0xA5u; // A4=10, I4=5
        auto out = Decode({8u, 4u, GxTextureFormat::IA4}, data);
        Check(out[0] == 85u && out[1] == 85u && out[2] == 85u && out[3] == 170u,
              "IA4 decodes alpha and intensity nibbles");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0x40u; data[1] = 0x92u;
        auto out = Decode({4u, 4u, GxTextureFormat::IA8}, data);
        Check(out[0] == 0x92u && out[1] == 0x92u && out[2] == 0x92u && out[3] == 0x40u,
              "IA8 decodes big-endian alpha/intensity byte pair");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        PutBe16(data.data(), 0xF800u);
        auto out = Decode({4u, 4u, GxTextureFormat::RGB565}, data);
        Check(out[0] == 255u && out[1] == 0u && out[2] == 0u && out[3] == 255u,
              "RGB565 decodes full-intensity red");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        PutBe16(data.data(), 0x8F00u); // opaque 5:5:5
        auto out = Decode({4u, 4u, GxTextureFormat::RGB5A3}, data);
        Check(out[3] == 255u, "RGB5A3 opaque mode sets full alpha");
        PutBe16(data.data(), 0x2F00u); // A3=2, RGB4=F,0,0
        out = Decode({4u, 4u, GxTextureFormat::RGB5A3}, data);
        Check(out[0] == 255u && out[3] == 73u,
              "RGB5A3 translucent mode decodes 3-bit alpha and 4-bit RGB");
    }
    {
        std::vector<std::uint8_t> data(64u, 0u);
        data[0] = 0x80u; data[1] = 0x11u;
        data[32] = 0x22u; data[33] = 0x33u;
        auto out = Decode({4u, 4u, GxTextureFormat::RGBA8}, data);
        Check(out[0] == 0x11u && out[1] == 0x22u && out[2] == 0x33u && out[3] == 0x80u,
              "RGBA8 decodes split AR and GB planes");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0x01u;
        std::vector<std::uint8_t> palette(4u, 0u);
        PutBe16(palette.data(), 0xF800u);
        PutBe16(palette.data() + 2u, 0x07E0u);
        auto out = Decode({8u, 8u, GxTextureFormat::C4}, data, palette);
        Check(out[0] == 255u && out[1] == 0u && out[2] == 0u &&
              out[4] == 0u && out[5] == 255u && out[6] == 0u,
              "C4 resolves packed indices through RGB565 palette");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 1u;
        std::vector<std::uint8_t> palette(4u, 0u);
        PutBe16(palette.data(), 0x0000u); PutBe16(palette.data() + 2u, 0xFFFFu);
        auto out = Decode({8u, 4u, GxTextureFormat::C8}, data, palette);
        Check(out[0] == 255u && out[1] == 255u && out[2] == 255u,
              "C8 resolves byte indices through palette");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        PutBe16(data.data(), 1u);
        std::vector<std::uint8_t> palette(4u, 0u);
        PutBe16(palette.data() + 2u, 0x001Fu);
        auto out = Decode({4u, 4u, GxTextureFormat::C14X2}, data, palette);
        Check(out[0] == 0u && out[1] == 0u && out[2] == 255u,
              "C14X2 masks index to 14 bits and resolves palette");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        for (unsigned block = 0; block < 4u; ++block) {
            PutBe16(data.data() + block * 8u, 0xF800u);
            PutBe16(data.data() + block * 8u + 2u, 0x07E0u);
        }
        auto out = Decode({8u, 8u, GxTextureFormat::CMPR}, data);
        Check(out[0] == 255u && out[1] == 0u && out[2] == 0u && out[3] == 255u,
              "CMPR decodes DXT1-style RGB565 endpoint block");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        data[0] = 0x01u;
        data[32u - 1u] = 0x00u;
        std::vector<std::uint8_t> palette(4u, 0u);
        PutBe16(palette.data(), 0x0000u);
        PutBe16(palette.data() + 2u, 0xFFFFu);
        auto out = Decode({8u, 4u, GxTextureFormat::C8}, data, palette,
                          GxPaletteFormat::IA8);
        Check(out[0] == 255u && out[1] == 255u && out[2] == 255u && out[3] == 255u,
              "IA8 palette entries decode as alpha/intensity");
    }
    {
        std::vector<std::uint8_t> data(32u, 0u);
        for (unsigned block = 0; block < 4u; ++block) {
            PutBe16(data.data() + block * 8u, 0x0000u);
            PutBe16(data.data() + block * 8u + 2u, 0xFFFFu);
            data[block * 8u + 4u] = 0xFFu;
            data[block * 8u + 5u] = 0xFFu;
            data[block * 8u + 6u] = 0xFFu;
            data[block * 8u + 7u] = 0xFFu;
        }
        auto out = Decode({8u, 8u, GxTextureFormat::CMPR}, data);
        Check(out[3] == 0u, "CMPR one-bit alpha selector emits transparent texels");
    }
    {
        std::vector<std::uint8_t> data(31u, 0u);
        std::vector<std::uint8_t> out(8u * 8u * 4u, 0u);
        Check(GxTextureDecoder::Decode({8u, 8u, GxTextureFormat::I4}, data.data(), data.size(),
              GxPaletteFormat::RGB565, nullptr, 0u, out.data(), out.size()) ==
              GxTextureStatus::TruncatedTextureData,
              "truncated tiled image is rejected");
        std::vector<std::uint8_t> full(32u, 0u);
        Check(GxTextureDecoder::Decode({8u, 8u, GxTextureFormat::I4}, full.data(), full.size(),
              GxPaletteFormat::RGB565, nullptr, 0u, out.data(), 4u) ==
              GxTextureStatus::OutputBufferTooSmall,
              "undersized output buffer is rejected");
        std::vector<std::uint8_t> indexed(32u, 0xFFu);
        std::vector<std::uint8_t> palette(2u, 0u);
        Check(GxTextureDecoder::Decode({8u, 8u, GxTextureFormat::C4}, indexed.data(), indexed.size(),
              GxPaletteFormat::RGB565, palette.data(), 1u, out.data(), out.size()) ==
              GxTextureStatus::PaletteIndexOutOfRange,
              "out-of-range palette index is rejected");
    }

    std::cout << (failures == 0u ? "GX texture tests passed\n" : "GX texture tests failed\n");
    return failures == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
}
