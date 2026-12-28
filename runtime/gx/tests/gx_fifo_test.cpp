#include "double_rock/gx_fifo.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {
int failures = 0;
void Check(bool condition, const char* label)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", label);
    if (!condition) ++failures;
}

struct Events {
    std::vector<double_rock::gx::GxEvent> values;
    std::vector<std::uint8_t> draw_bytes;
    std::size_t next_draw_offset{};
    bool draw_final_seen{};
};

void OnEvent(void* context, const double_rock::gx::GxEvent& event) noexcept
{
    auto* events = static_cast<Events*>(context);
    if (events != nullptr)
        events->values.push_back(event);
}

void OnDrawData(void* context, const double_rock::gx::GxEvent&,
                const std::uint8_t* bytes, std::size_t length,
                std::size_t offset, bool final_chunk) noexcept
{
    auto* events = static_cast<Events*>(context);
    if (events == nullptr || bytes == nullptr || offset != events->next_draw_offset)
        return;
    events->draw_bytes.insert(events->draw_bytes.end(), bytes, bytes + length);
    events->next_draw_offset += length;
    events->draw_final_seen = events->draw_final_seen || final_chunk;
}

void PutBe32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
    out.push_back(static_cast<std::uint8_t>(value >> 24u));
    out.push_back(static_cast<std::uint8_t>(value >> 16u));
    out.push_back(static_cast<std::uint8_t>(value >> 8u));
    out.push_back(static_cast<std::uint8_t>(value));
}

void CpLoad(std::vector<std::uint8_t>& out, std::uint8_t reg,
            std::uint32_t value)
{
    out.push_back(0x08u);
    out.push_back(reg);
    PutBe32(out, value);
}

struct DisplayListFixture {
    double_rock::gx::GxFifo* fifo{};
    std::vector<std::uint8_t> commands;
    std::uint32_t expected_address{};
};

bool ExecuteDisplayList(void* context,
                        const double_rock::gx::GxEvent& event) noexcept
{
    auto* fixture = static_cast<DisplayListFixture*>(context);
    if (fixture == nullptr || fixture->fifo == nullptr ||
        event.type != double_rock::gx::GxEventType::DisplayList ||
        event.address != fixture->expected_address ||
        event.length != fixture->commands.size())
        return false;
    return fixture->fifo->Feed(fixture->commands.data(), fixture->commands.size()) &&
           fixture->fifo->AtCommandBoundary();
}

bool RejectDisplayList(void*, const double_rock::gx::GxEvent&) noexcept
{
    return false;
}
} // namespace

int main()
{
    using namespace double_rock::gx;
    GxFifo fifo;
    Events events;
    fifo.SetEventCallback(&events, &OnEvent);
    fifo.SetDrawDataCallback(&events, &OnDrawData);

    // The MM9 immediate-mode sprite path uses position + texture coordinates.
    // Configure the command parser with the corresponding direct attributes.
    std::vector<std::uint8_t> stream;
    CpLoad(stream, 0x50u, 1u << 9u); // VCD_LO: direct position
    CpLoad(stream, 0x60u, 1u);       // VCD_HI: direct TEX0
    const std::uint32_t vatA = 0x00000007u | (1u << 21u) | (3u << 22u);
    CpLoad(stream, 0x70u, vatA);     // 3 x s16 position, 2 x s16 TEX0

    Check(fifo.Feed(stream.data(), stream.size()),
          "accepts split-safe CP register load packets");
    Check(fifo.cp()[0x50u] == (1u << 9u) && fifo.cp()[0x60u] == 1u &&
          fifo.cp()[0x70u] == vatA,
          "updates VCD and VAT register state");
    Check(GxFifo::VertexSize(fifo.cp(), 0u) == 10u,
          "derives the MM9 immediate sprite vertex width from VCD/VAT");

    // BP state and write mask are decoded in bus order.
    const std::uint8_t bp_mask[] = {0x61u, 0xFEu, 0xFFu, 0xFFu, 0xFFu};
    const std::uint8_t bp_value[] = {0x61u, 0x12u, 0x12u, 0x34u, 0x56u};
    Check(fifo.Feed(bp_mask, sizeof(bp_mask)) &&
          fifo.Feed(bp_value, sizeof(bp_value)) &&
          fifo.bp()[0x12u] == 0x00123456u,
          "decodes BP register writes and the BP write mask");

    // TX_LOADTLUT records a main-memory palette upload into GX texture memory.
    const auto load_bp = [&fifo](std::uint32_t value) {
        std::vector<std::uint8_t> stream{0x61u};
        PutBe32(stream, value);
        return fifo.Feed(stream.data(), stream.size());
    };
    std::array<GxTlutLoad, GxFifo::kTextureUnitCount> palettes{};
    Check(load_bp((0x64u << 24u) | 0x001234u) && // source in 32-byte units
          load_bp((0x65u << 24u) | (1u << 10u) | 0x123u) &&
          load_bp((0x98u << 24u) | 0x123u) &&
          fifo.ActiveTlutLoads(palettes) == 1u &&
          palettes[0].source_address == 0x00024680u &&
          palettes[0].tmem_offset == 0x123u &&
          palettes[0].entry_count == 16u,
          "records TX_LOADTLUT source, TMEM offset and 16-entry block count");
    // DR-144: MM9 loads several hundred palettes before it uses the first.
    bool loaded = true;
    for (std::uint32_t slot = 0u; slot < 368u; ++slot)
        loaded = load_bp((0x64u << 24u) | (0x2000u + slot * 16u)) &&
                 load_bp((0x65u << 24u) | (16u << 10u) | (0x200u + slot)) && loaded;
    Check(loaded && load_bp((0x98u << 24u) | (2u << 10u) | 0x200u) &&
          load_bp((0xB8u << 24u) | (2u << 10u) | 0x36Fu) &&
          fifo.ActiveTlutLoads(palettes) == 2u &&
          palettes[0].source_address == 0x40000u && palettes[0].entry_count == 256u &&
          palettes[1].source_address == 0x40000u + 367u * 512u,
          "keeps every loaded palette");
    Check(load_bp((0x65u << 24u) | (64u << 10u) | 0x100u) &&
          load_bp((0x98u << 24u) | 0x102u) && fifo.ActiveTlutLoads(palettes) == 2u &&
          palettes[0].tmem_offset == 0x102u && palettes[0].entry_count == 512u,
          "selects a palette inside a larger load");

    // XF: count-minus-one=1 means two consecutive words at 0x1000.
    const std::uint8_t xf[] = {
        0x10u, 0x00u, 0x01u, 0x10u, 0x00u,
        0xDEu, 0xADu, 0xBEu, 0xEFu, 0x01u, 0x02u, 0x03u, 0x04u
    };
    Check(fifo.Feed(xf, 3u), "retains a partial XF header between FIFO writes");
    Check(fifo.Feed(xf + 3u, sizeof(xf) - 3u),
          "completes a multi-register XF load across separate writes");
    Check(fifo.xf()[0x1000u] == 0xDEADBEEFu &&
          fifo.xf()[0x1001u] == 0x01020304u,
          "stores XF words at the selected register addresses");

    // A 4-vertex quad, 10 bytes each. Split the 40-byte payload across feeds.
    std::vector<std::uint8_t> draw = {0x80u, 0x00u, 0x04u};
    for (unsigned i = 0; i < 40u; ++i)
        draw.push_back(static_cast<std::uint8_t>(i));
    Check(fifo.Feed(draw.data(), 17u),
          "accepts a partial immediate-mode quad payload");
    Check(fifo.stats().draw_commands == 0u,
          "does not publish a draw before its full vertex payload arrives");
    Check(fifo.Feed(draw.data() + 17u, draw.size() - 17u),
          "finishes the immediate-mode quad payload");
    Check(fifo.stats().draw_commands == 1u && fifo.stats().draw_vertices == 4u &&
          fifo.stats().draw_payload_bytes == 40u,
          "counts decoded quad vertices and payload bytes");
    bool raw_draw_matches = events.draw_bytes.size() == 40u &&
                            events.next_draw_offset == 40u &&
                            events.draw_final_seen;
    for (std::size_t i = 0; raw_draw_matches && i < events.draw_bytes.size(); ++i)
        raw_draw_matches = events.draw_bytes[i] == static_cast<std::uint8_t>(i);
    Check(raw_draw_matches,
          "streams raw vertex bytes to the renderer callback across split FIFO writes");

    bool saw_draw = false;
    for (const auto& event : events.values) {
        if (event.type == GxEventType::Draw && event.primitive == 0x80u &&
            event.vertex_count == 4u && event.vertex_size == 10u &&
            event.length == 40u)
            saw_draw = true;
    }
    Check(saw_draw, "emits draw metadata for the MM9 four-vertex quad");

    const std::uint8_t display_list[] = {
        0x40u, 0x80u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x20u
    };
    Check(fifo.Feed(display_list, sizeof(display_list)) &&
          fifo.stats().display_lists == 1u,
          "decodes display-list call address and byte length");

    GxFifo nested_fifo;
    DisplayListFixture nested{};
    nested.fifo = &nested_fifo;
    nested.expected_address = 0x80001000u;
    CpLoad(nested.commands, 0x55u, 0x12345678u);
    nested_fifo.SetDisplayListCallback(&nested, &ExecuteDisplayList);
    std::vector<std::uint8_t> nested_call = {0x40u};
    PutBe32(nested_call, nested.expected_address);
    PutBe32(nested_call, static_cast<std::uint32_t>(nested.commands.size()));
    Check(nested_fifo.Feed(nested_call.data(), nested_call.size()) &&
          nested_fifo.AtCommandBoundary(),
          "executes a display-list command stream reentrantly at the call site");
    Check(nested_fifo.cp()[0x55u] == 0x12345678u &&
          nested_fifo.stats().bytes_received ==
              nested_call.size() + nested.commands.size(),
          "nested display-list commands update the shared GX state in order");

    GxFifo rejected_fifo;
    rejected_fifo.SetDisplayListCallback(nullptr, &RejectDisplayList);
    Check(!rejected_fifo.Feed(display_list, sizeof(display_list)) &&
          rejected_fifo.status() == GxFifoStatus::InvalidDisplayList,
          "fails closed when a display-list callback rejects a guest range");

    const std::uint8_t invalidation = 0x48u;
    Check(fifo.Feed(&invalidation, 1u) &&
          fifo.stats().vertex_cache_invalidations == 1u,
          "handles vertex-cache invalidation commands");

    const std::uint8_t unknown = 0xFFu;
    Check(!fifo.Feed(&unknown, 1u) &&
          fifo.status() == GxFifoStatus::UnknownOpcode &&
          fifo.error_opcode() == 0xFFu,
          "fails closed on an unsupported GX opcode instead of desynchronizing silently");

    fifo.Reset();
    Check(fifo.status() == GxFifoStatus::Ok && fifo.stats().bytes_received == 0u &&
          fifo.cp()[0x50u] == 0u,
          "reset clears GX command state and stream parser state");

    std::printf("\n%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
