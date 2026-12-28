#include "double_rock/gx_vertex.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace double_rock::gx {
namespace {
std::uint32_t ComponentBytes(std::uint8_t format) noexcept
{
    if (format <= 1u) return 1u;
    if (format <= 3u) return 2u;
    if (format == 4u) return 4u;
    return 0u;
}

std::uint32_t ColorBytes(std::uint8_t format) noexcept
{
    switch (format) {
    case 0u: case 3u: return 2u;
    case 1u: case 4u: return 3u;
    case 2u: case 5u: return 4u;
    default: return 0u;
    }
}

std::uint32_t ReadBe(const std::uint8_t* p, std::uint32_t n) noexcept
{
    std::uint32_t value = 0u;
    for (std::uint32_t i = 0; i < n; ++i)
        value = (value << 8u) | p[i];
    return value;
}

// 2^-shift, exactly: the fixed-point scale of a vertex attribute.
float FixedScale(std::uint8_t shift) noexcept
{
    const std::uint32_t bits = (127u - (shift & 31u)) << 23u;
    float scale = 0.0f;
    std::memcpy(&scale, &bits, sizeof(scale));
    return scale;
}

float ReadNumeric(const std::uint8_t* p, std::uint8_t format,
                  std::uint8_t shift, bool normal) noexcept
{
    if (format == 4u) {
        const std::uint32_t bits = ReadBe(p, 4u);
        float result = 0.0f;
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }
    if (format == 0u) {
        const float value = static_cast<float>(p[0]);
        return normal ? value / 127.0f : value * FixedScale(shift);
    }
    if (format == 1u) {
        const auto value = static_cast<std::int8_t>(p[0]);
        return normal ? static_cast<float>(value) / 127.0f
                      : static_cast<float>(value) * FixedScale(shift);
    }
    const std::uint32_t raw = ReadBe(p, 2u);
    if (format == 2u) {
        const float value = static_cast<float>(raw);
        return normal ? value / 32767.0f : value * FixedScale(shift);
    }
    const auto value = static_cast<std::int16_t>(raw);
    return normal ? static_cast<float>(value) / 32767.0f
                  : static_cast<float>(value) * FixedScale(shift);
}

float U6(std::uint32_t v) noexcept { return static_cast<float>(v) / 63.0f; }
float U5(std::uint32_t v) noexcept { return static_cast<float>(v) / 31.0f; }
float U4(std::uint32_t v) noexcept { return static_cast<float>(v) / 15.0f; }

bool DecodeColor(const std::uint8_t* p, std::uint8_t format,
                 std::array<float, 4>& out) noexcept
{
    out = {0.0f, 0.0f, 0.0f, 1.0f};
    switch (format) {
    case 0u: {
        const std::uint32_t v = ReadBe(p, 2u);
        out[0] = U5((v >> 11u) & 31u);
        out[1] = static_cast<float>((v >> 5u) & 63u) / 63.0f;
        out[2] = U5(v & 31u);
        return true;
    }
    case 1u:
    case 2u:
        out[0] = p[0] / 255.0f;
        out[1] = p[1] / 255.0f;
        out[2] = p[2] / 255.0f;
        if (format == 2u) out[3] = p[3] / 255.0f;
        return true;
    case 3u: {
        const std::uint32_t v = ReadBe(p, 2u);
        out[0] = U4((v >> 12u) & 15u);
        out[1] = U4((v >> 8u) & 15u);
        out[2] = U4((v >> 4u) & 15u);
        out[3] = U4(v & 15u);
        return true;
    }
    case 4u: {
        const std::uint32_t v = ReadBe(p, 3u);
        out[0] = U6((v >> 18u) & 63u);
        out[1] = U6((v >> 12u) & 63u);
        out[2] = U6((v >> 6u) & 63u);
        out[3] = U6(v & 63u);
        return true;
    }
    case 5u:
        out[0] = p[0] / 255.0f;
        out[1] = p[1] / 255.0f;
        out[2] = p[2] / 255.0f;
        out[3] = p[3] / 255.0f;
        return true;
    default:
        return false;
    }
}
} // namespace

void GxVertexDecoder::Reset() noexcept
{
    attributes_ = {};
    layout_reusable_ = false;
    xf_registers_.fill(0u);
    position_matrix_base_ = kNoMatrix;
    view_.read = false;
    position_matrix_index_offset_ = 0xFFFFu;
    attribute_count_ = 0u;
    vertex_size_ = 0u;
    vertex_count_ = 0u;
    vertices_seen_ = 0u;
    vertex_bytes_.fill(0u);
    vertex_bytes_used_ = 0u;
    expected_offset_ = 0u;
    draw_active_ = false;
    primitive_ = 0u;
    status_ = GxVertexStatus::Ok;
    stats_ = {};
    first_ = {};
    previous_ = {};
    previous2_ = {};
    quad_[0] = {}; quad_[1] = {}; quad_[2] = {}; quad_[3] = {};
    primitive_vertices_ = 0u;
    strip_triangles_ = 0u;
}

void GxVertexDecoder::SetTriangleCallback(void* context,
                                          GxTriangleCallback callback) noexcept
{
    callback_context_ = context;
    callback_ = callback;
}

void GxVertexDecoder::SetQuadCallback(void* context, GxQuadCallback callback) noexcept
{
    quad_context_ = context;
    quad_callback_ = callback;
}

void GxVertexDecoder::SetGuestMemoryReader(void* context,
                                           GuestMemoryRead reader) noexcept
{
    memory_context_ = context;
    memory_reader_ = reader;
}

void GxVertexDecoder::SetXfRegisters(
    const std::array<std::uint32_t, GxFifo::kXfRegisterCount>& registers) noexcept
{
    // Called for every draw: copy only the banks the transform below reads
    // (position matrices, normal matrices, viewport and projection).
    const auto copy = [&](std::size_t begin, std::size_t end) {
        std::copy(registers.begin() + begin, registers.begin() + end,
                  xf_registers_.begin() + begin);
    };
    copy(0u, 0x100u);
    copy(0x400u, 0x460u);
    copy(0x1018u, 0x1028u);
    position_matrix_base_ = kNoMatrix;
    view_.read = false;
}

void GxVertexDecoder::Fail(GxVertexStatus status) noexcept
{
    status_ = status;
    draw_active_ = false;
    ++stats_.unsupported_draws;
}

bool GxVertexDecoder::BuildLayout(
    const std::array<std::uint32_t, 256>& cp) noexcept
{
    attributes_ = {};
    attribute_count_ = 0u;
    std::uint32_t cursor = 0u;
    const std::uint32_t vcd_lo = cp[0x50u];
    const std::uint32_t vcd_hi = cp[0x60u];

    // Matrix-index fields occupy one byte apiece and precede vertex attributes.
    for (unsigned i = 0u; i < 9u; ++i)
        cursor += (vcd_lo >> i) & 1u;

    const std::uint32_t vat_a = cp[0x70u + (draw_vat_ & 7u)];
    const std::uint32_t vat_b = cp[0x80u + (draw_vat_ & 7u)];
    const std::uint32_t vat_c = cp[0x90u + (draw_vat_ & 7u)];

    auto add_attribute = [&](AttributeKind kind, std::uint8_t index,
                             std::uint8_t components, std::uint8_t format,
                             std::uint8_t shift, std::uint8_t array_id,
                             std::uint32_t mode, std::uint8_t index_count,
                             std::uint32_t direct_data_size) noexcept -> bool {
        if (attribute_count_ >= attributes_.size() || components == 0u)
            return false;
        const std::uint32_t component_bytes = ComponentBytes(format);
        if (component_bytes == 0u)
            return false;
        const std::uint32_t data_size = direct_data_size != 0u
            ? direct_data_size : component_bytes * components;
        Attribute a{};
        a.kind = kind;
        a.index = index;
        a.components = components;
        a.format = format;
        a.shift = shift;
        a.bytes_per_component = static_cast<std::uint8_t>(component_bytes);
        a.data_size = static_cast<std::uint16_t>(data_size);
        if (mode == 1u) {
            a.offset = static_cast<std::uint16_t>(cursor);
            a.byte_size = static_cast<std::uint16_t>(data_size);
            cursor += data_size;
        } else if (mode == 2u || mode == 3u) {
            a.indexed = true;
            a.array_id = array_id;
            a.index_size = mode == 2u ? 1u : 2u;
            a.index_count = index_count;
            a.offset = static_cast<std::uint16_t>(cursor);
            a.byte_size = static_cast<std::uint16_t>(a.index_size * index_count);
            a.array_base = cp[0xA0u + array_id];
            a.array_stride = static_cast<std::uint16_t>(cp[0xB0u + array_id] & 0xFFu);
            if (a.array_base == 0u || a.array_stride == 0u ||
                a.array_stride < a.data_size)
                return false;
            cursor += a.byte_size;
        } else {
            return mode == 0u;
        }
        if (cursor > kMaxVertexBytes || data_size > kMaxVertexBytes)
            return false;
        attributes_[attribute_count_++] = a;
        return true;
    };

    auto add_color = [&](AttributeKind kind, std::uint8_t index,
                         std::uint8_t format, std::uint32_t mode,
                         std::uint8_t array_id) noexcept -> bool {
        const std::uint32_t bytes = ColorBytes(format);
        if (bytes == 0u || attribute_count_ >= attributes_.size())
            return false;
        Attribute a{};
        a.kind = kind;
        a.index = index;
        a.components = 4u;
        a.format = format;
        a.data_size = static_cast<std::uint16_t>(bytes);
        if (mode == 1u) {
            a.offset = static_cast<std::uint16_t>(cursor);
            a.byte_size = static_cast<std::uint16_t>(bytes);
            cursor += bytes;
        } else if (mode == 2u || mode == 3u) {
            a.indexed = true;
            a.array_id = array_id;
            a.index_size = mode == 2u ? 1u : 2u;
            a.offset = static_cast<std::uint16_t>(cursor);
            a.byte_size = a.index_size;
            a.array_base = cp[0xA0u + array_id];
            a.array_stride = static_cast<std::uint16_t>(cp[0xB0u + array_id] & 0xFFu);
            if (a.array_base == 0u || a.array_stride == 0u || a.array_stride < bytes)
                return false;
            cursor += a.byte_size;
        } else {
            return mode == 0u;
        }
        if (cursor > kMaxVertexBytes) return false;
        attributes_[attribute_count_++] = a;
        return true;
    };

    const std::uint32_t pos_mode = (vcd_lo >> 9u) & 3u;
    const std::uint8_t pos_count = (vat_a & 1u) != 0u ? 3u : 2u;
    const std::uint8_t pos_format = static_cast<std::uint8_t>((vat_a >> 1u) & 7u);
    const std::uint8_t pos_shift = static_cast<std::uint8_t>((vat_a >> 4u) & 31u);
    if (pos_mode != 0u && !add_attribute(AttributeKind::Position, 0u,
            pos_count, pos_format, pos_shift, 0u, pos_mode, 1u, 0u)) {
        Fail(pos_mode >= 2u ? GxVertexStatus::InvalidArrayLayout
                            : GxVertexStatus::UnsupportedComponentFormat);
        return false;
    }

    const std::uint32_t nrm_mode = (vcd_lo >> 11u) & 3u;
    const bool nbt = ((vat_a >> 9u) & 1u) != 0u;
    const bool nbt_index3 = ((vat_a >> 31u) & 1u) != 0u;
    const std::uint8_t nrm_format = static_cast<std::uint8_t>((vat_a >> 10u) & 7u);
    if (nrm_mode != 0u) {
        const std::uint8_t count = (nbt && (nrm_mode == 1u || !nbt_index3)) ? 9u : 3u;
        const std::uint8_t index_count = (nbt && nrm_mode >= 2u && nbt_index3) ? 3u : 1u;
        if (!add_attribute(AttributeKind::Normal, 0u, count, nrm_format, 0u,
                           1u, nrm_mode, index_count, 0u)) {
            Fail(nrm_mode >= 2u ? GxVertexStatus::InvalidArrayLayout
                                : GxVertexStatus::UnsupportedComponentFormat);
            return false;
        }
    }

    const std::uint32_t color_modes[2] = {
        (vcd_lo >> 13u) & 3u, (vcd_lo >> 15u) & 3u
    };
    const std::uint8_t color_formats[2] = {
        static_cast<std::uint8_t>((vat_a >> 14u) & 7u),
        static_cast<std::uint8_t>((vat_a >> 18u) & 7u)
    };
    for (std::uint8_t i = 0u; i < 2u; ++i) {
        if (color_modes[i] != 0u && !add_color(
                i == 0u ? AttributeKind::Color0 : AttributeKind::Color1,
                i, color_formats[i], color_modes[i],
                static_cast<std::uint8_t>(2u + i))) {
            Fail(color_modes[i] >= 2u ? GxVertexStatus::InvalidArrayLayout
                                      : GxVertexStatus::UnsupportedColorFormat);
            return false;
        }
    }

    const std::uint32_t tex_modes[8] = {
        (vcd_hi >> 0u) & 3u, (vcd_hi >> 2u) & 3u,
        (vcd_hi >> 4u) & 3u, (vcd_hi >> 6u) & 3u,
        (vcd_hi >> 8u) & 3u, (vcd_hi >> 10u) & 3u,
        (vcd_hi >> 12u) & 3u, (vcd_hi >> 14u) & 3u
    };
    const std::uint32_t tex_count[8] = {
        (vat_a >> 21u) & 1u, vat_b & 1u, (vat_b >> 9u) & 1u,
        (vat_b >> 18u) & 1u, (vat_b >> 27u) & 1u,
        (vat_c >> 5u) & 1u, (vat_c >> 14u) & 1u, (vat_c >> 23u) & 1u
    };
    const std::uint32_t tex_format[8] = {
        (vat_a >> 22u) & 7u, (vat_b >> 1u) & 7u, (vat_b >> 10u) & 7u,
        (vat_b >> 19u) & 7u, (vat_b >> 28u) & 7u,
        (vat_c >> 6u) & 7u, (vat_c >> 15u) & 7u, (vat_c >> 24u) & 7u
    };
    const std::uint32_t tex_shift[8] = {
        (vat_a >> 25u) & 31u, (vat_b >> 4u) & 31u,
        (vat_b >> 13u) & 31u, (vat_b >> 22u) & 31u,
        (vat_c >> 0u) & 31u, (vat_c >> 9u) & 31u,
        (vat_c >> 18u) & 31u, (vat_c >> 27u) & 31u
    };
    for (std::uint8_t i = 0u; i < 8u; ++i) {
        if (tex_modes[i] == 0u) continue;
        const std::uint8_t components = tex_count[i] != 0u ? 2u : 1u;
        if (!add_attribute(AttributeKind::TexCoord, i, components,
                static_cast<std::uint8_t>(tex_format[i]),
                static_cast<std::uint8_t>(tex_shift[i]),
                static_cast<std::uint8_t>(4u + i), tex_modes[i], 1u, 0u)) {
            Fail(tex_modes[i] >= 2u ? GxVertexStatus::InvalidArrayLayout
                                    : GxVertexStatus::UnsupportedComponentFormat);
            return false;
        }
    }

    if (cursor != vertex_size_) {
        Fail(GxVertexStatus::VertexLayoutMismatch);
        return false;
    }
    for (std::size_t i = 0u; i < attribute_count_; ++i) {
        if (attributes_[i].indexed && memory_reader_ == nullptr) {
            Fail(GxVertexStatus::MissingGuestMemoryReader);
            return false;
        }
    }
    return true;
}

bool GxVertexDecoder::BeginDraw(
    const GxEvent& draw,
    const std::array<std::uint32_t, 256>& cp) noexcept
{
    if (draw.type != GxEventType::Draw || draw.vertex_size > kMaxVertexBytes) {
        Fail(GxVertexStatus::InvalidArgument);
        return false;
    }
    status_ = GxVertexStatus::Ok;
    draw_active_ = false;
    vertex_size_ = draw.vertex_size;
    draw_vat_ = draw.vat & 7u;
    vertex_count_ = draw.vertex_count;
    vertices_seen_ = 0u;
    expected_offset_ = 0u;
    vertex_bytes_used_ = 0u;
    primitive_ = draw.primitive;
    primitive_vertices_ = 0u;
    strip_triangles_ = 0u;
    // Most draws have the layout of the one before. Indexed attributes also
    // depend on array registers and the reader, so those are always built.
    const std::array<std::uint32_t, 6> layout{
        cp[0x50u], cp[0x60u], cp[0x70u + draw_vat_], cp[0x80u + draw_vat_],
        cp[0x90u + draw_vat_],
        static_cast<std::uint32_t>(draw_vat_) << 16u | vertex_size_};
    if (!layout_reusable_ || layout != layout_key_) {
        layout_reusable_ = false;
        if (!BuildLayout(cp)) return false;
        layout_key_ = layout;
        layout_reusable_ = true;
        for (std::size_t i = 0u; i < attribute_count_; ++i)
            layout_reusable_ = layout_reusable_ && !attributes_[i].indexed;
    }
    if (vertex_size_ == 0u && vertex_count_ != 0u) {
        Fail(GxVertexStatus::VertexLayoutMismatch);
        return false;
    }
    draw_active_ = true;
    ++stats_.draws;
    return true;
}

bool GxVertexDecoder::FetchIndexedAttribute(
    const Attribute& attribute, const std::uint8_t* index_bytes,
    std::uint8_t* destination) noexcept
{
    if (!attribute.indexed || index_bytes == nullptr || destination == nullptr ||
        memory_reader_ == nullptr)
        return false;
    for (std::uint8_t i = 0u; i < attribute.index_count; ++i) {
        const std::uint32_t index = attribute.index_size == 1u
            ? index_bytes[i]
            : (static_cast<std::uint32_t>(index_bytes[i * 2u]) << 8u) |
               static_cast<std::uint32_t>(index_bytes[i * 2u + 1u]);
        const std::uint64_t address = static_cast<std::uint64_t>(attribute.array_base) +
            static_cast<std::uint64_t>(index) * attribute.array_stride;
        if (address > UINT32_MAX ||
            address + attribute.data_size > static_cast<std::uint64_t>(UINT32_MAX) + 1u)
            return false;
        if (!memory_reader_(memory_context_, static_cast<std::uint32_t>(address),
                            destination + static_cast<std::size_t>(i) * attribute.data_size,
                            attribute.data_size))
            return false;
    }
    return true;
}

bool GxVertexDecoder::DecodeVertex(const std::uint8_t* bytes,
                                   GxVertex& vertex) noexcept
{
    vertex = {};
    std::array<std::uint8_t, kMaxVertexBytes> fetched; // filled when used
    for (std::uint8_t aidx = 0u; aidx < attribute_count_; ++aidx) {
        const Attribute& a = attributes_[aidx];
        const std::uint8_t* p = bytes + a.offset;
        if (a.indexed) {
            fetched.fill(0u);
            if (!FetchIndexedAttribute(a, p, fetched.data())) {
                Fail(GxVertexStatus::IndexedFetchFailed);
                return false;
            }
            p = fetched.data();
        }
        if (a.kind == AttributeKind::Color0 || a.kind == AttributeKind::Color1) {
            auto& color = vertex.colors[a.kind == AttributeKind::Color0 ? 0u : 1u];
            if (!DecodeColor(p, a.format, color)) {
                Fail(GxVertexStatus::UnsupportedColorFormat); return false;
            }
            vertex.color_mask |= static_cast<std::uint8_t>(1u << a.index);
            continue;
        }
        if (a.kind == AttributeKind::Normal && a.indexed && a.index_count == 3u) {
            std::array<float, 3>* vectors[3] = {
                &vertex.normal, &vertex.binormal, &vertex.tangent
            };
            for (unsigned n = 0u; n < 3u; ++n) {
                const std::uint8_t* np = p + n * a.data_size;
                for (unsigned c = 0u; c < 3u; ++c)
                    (*vectors[n])[c] = ReadNumeric(np + c * a.bytes_per_component,
                                                   a.format, a.shift, true);
            }
            vertex.has_normal = true;
            vertex.has_binormal_tangent = true;
            continue;
        }
        float values[9]{};
        for (std::uint8_t c = 0u; c < a.components; ++c) {
            values[c] = ReadNumeric(p + c * a.bytes_per_component,
                                    a.format, a.shift,
                                    a.kind == AttributeKind::Normal);
        }
        switch (a.kind) {
        case AttributeKind::Position:
            for (std::uint8_t c = 0u; c < a.components && c < 3u; ++c)
                vertex.position[c] = values[c];
            vertex.has_position = true;
            break;
        case AttributeKind::Normal:
            for (std::uint8_t c = 0u; c < 3u; ++c)
                vertex.normal[c] = values[c];
            vertex.has_normal = true;
            if (a.components == 9u) {
                for (std::uint8_t c = 0u; c < 3u; ++c) {
                    vertex.binormal[c] = values[3u + c];
                    vertex.tangent[c] = values[6u + c];
                }
                vertex.has_binormal_tangent = true;
            }
            break;
        case AttributeKind::TexCoord:
            vertex.texcoords[a.index][0] = values[0];
            if (a.components > 1u) vertex.texcoords[a.index][1] = values[1];
            vertex.texcoord_mask |= static_cast<std::uint8_t>(1u << a.index);
            break;
        case AttributeKind::Color0:
        case AttributeKind::Color1:
            break;
        }
    }

    if (position_matrix_index_offset_ != 0xFFFFu) {
        vertex.position_matrix_index = bytes[position_matrix_index_offset_] & 0x3Fu;
        vertex.has_position_matrix_index = true;
    } else {
        // GXSetCurrentMtx writes the default PN matrix selector to XF register 24.
        vertex.position_matrix_index = static_cast<std::uint8_t>(xf_registers_[0x18u] & 0x3Fu);
    }
    ApplyXfTransform(vertex);
    return true;
}

void GxVertexDecoder::ReadView() noexcept
{
    view_ = {};
    view_.read = true;
    bool loaded = false, finite = true;
    for (std::uint32_t i = 0u; i < 6u; ++i) {
        std::memcpy(&view_.projection[i], &xf_registers_[0x1020u + i], sizeof(float));
        loaded = loaded || xf_registers_[0x1020u + i] != 0u;
        finite = finite && std::isfinite(view_.projection[i]);
    }
    view_.projected = loaded && finite;
    view_.orthographic = (xf_registers_[0x1026u] & 1u) != 0u;
    // XF viewport registers 0x101A..0x101F contain sx, sy, sz, ox, oy, oz.
    finite = true;
    for (std::uint32_t i = 0u; i < 6u; ++i) {
        std::memcpy(&view_.viewport[i], &xf_registers_[0x101Au + i], sizeof(float));
        finite = finite && std::isfinite(view_.viewport[i]);
    }
    view_.placed = finite && (view_.viewport[0] != 0.0f || view_.viewport[1] != 0.0f ||
                              view_.viewport[2] != 0.0f);
}

void GxVertexDecoder::ApplyXfTransform(GxVertex& vertex) noexcept
{
    if (!vertex.has_position)
        return;

    const auto word_to_float = [](std::uint32_t bits) noexcept {
        float value = 0.0f;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    };
    const std::uint32_t matrix_base =
        static_cast<std::uint32_t>(vertex.position_matrix_index) * 4u;
    if (matrix_base + 11u >= 0x100u) {
        ++stats_.xf_invalid_matrix_indices;
        return;
    }

    // The vertices of a draw nearly always share one matrix: check it once.
    if (matrix_base != position_matrix_base_) {
        position_matrix_base_ = matrix_base;
        position_matrix_finite_ = true;
        position_matrix_has_data_ = false;
        for (std::uint32_t i = 0u; i < 12u; ++i) {
            position_matrix_[i] = word_to_float(xf_registers_[matrix_base + i]);
            position_matrix_has_data_ =
                position_matrix_has_data_ || xf_registers_[matrix_base + i] != 0u;
            position_matrix_finite_ =
                position_matrix_finite_ && std::isfinite(position_matrix_[i]);
        }
    }
    if (!position_matrix_finite_) {
        ++stats_.xf_invalid_matrix_indices;
        return;
    }
    const std::array<float, 12>& position_matrix = position_matrix_;
    const bool matrix_has_data = position_matrix_has_data_;

    if (matrix_has_data) {
        for (std::size_t row = 0u; row < 3u; ++row) {
            const std::size_t base = row * 4u;
            vertex.eye_position[row] =
                position_matrix[base] * vertex.position[0] +
                position_matrix[base + 1u] * vertex.position[1] +
                position_matrix[base + 2u] * vertex.position[2] +
                position_matrix[base + 3u];
        }
        vertex.has_eye_position = true;
        ++stats_.xf_vertices_transformed;
    } else {
        // XF matrix memory is uninitialized until the guest loads it. Preserve
        // object-space coordinates rather than turning every vertex into zero.
        vertex.eye_position = vertex.position;
        vertex.has_eye_position = true;
        ++stats_.xf_uninitialized_matrices;
    }

    if (vertex.has_normal) {
        const std::uint32_t normal_base =
            0x400u + static_cast<std::uint32_t>(vertex.position_matrix_index) * 3u;
        if (normal_base + 8u < 0x460u) {
            bool normal_has_data = false;
            float normal_matrix[9]{};
            for (std::uint32_t i = 0u; i < 9u; ++i) {
                normal_matrix[i] = word_to_float(xf_registers_[normal_base + i]);
                normal_has_data = normal_has_data || xf_registers_[normal_base + i] != 0u;
            }
            if (normal_has_data) {
                for (std::size_t row = 0u; row < 3u; ++row) {
                    const std::size_t base = row * 3u;
                    vertex.transformed_normal[row] =
                        normal_matrix[base] * vertex.normal[0] +
                        normal_matrix[base + 1u] * vertex.normal[1] +
                        normal_matrix[base + 2u] * vertex.normal[2];
                }
                vertex.has_transformed_normal = true;
            }
        }
    }

    // GXSetProjection uploads six packed coefficients at XF[0x1020..0x1025]
    // and the projection mode at XF[0x1026] (0=perspective, 1=orthographic).
    if (!view_.read) ReadView();
    if (!view_.projected)
        return;
    const std::array<float, 6>& projection = view_.projection;

    const float x = vertex.eye_position[0];
    const float y = vertex.eye_position[1];
    const float z = vertex.eye_position[2];
    if (view_.orthographic) {
        vertex.clip_position = {
            x * projection[0] + projection[1],
            y * projection[2] + projection[3],
            z * projection[4] + projection[5],
            1.0f
        };
    } else {
        vertex.clip_position = {
            x * projection[0] + z * projection[1],
            y * projection[2] + z * projection[3],
            z * projection[4] + projection[5],
            -z
        };
    }
    vertex.has_clip_position = true;
    ++stats_.xf_vertices_projected;

    if (!view_.placed)
        return;
    const auto [sx, sy, sz, ox, oy, oz] = view_.viewport;
    const float inv_w = std::fabs(vertex.clip_position[3]) > 1.0e-20f
        ? 1.0f / vertex.clip_position[3] : 0.0f;
    const float ndc_x = vertex.clip_position[0] * inv_w;
    const float ndc_y = vertex.clip_position[1] * inv_w;
    const float ndc_z = vertex.clip_position[2] * inv_w;
    vertex.screen_position = {
        ox + sx * ndc_x,
        oy + sy * ndc_y,
        oz + sz * ndc_z
    };
    vertex.has_screen_position = true;
}

void GxVertexDecoder::EmitTriangle(const GxVertex& a, const GxVertex& b,
                                   const GxVertex& c) noexcept
{
    const GxTriangle triangle{{a, b, c}, primitive_};
    ++stats_.triangles_emitted;
    if (callback_ != nullptr) callback_(callback_context_, triangle);
}

void GxVertexDecoder::AcceptQuadVertex() noexcept
{
    ++stats_.vertices_decoded;
    if (++primitive_vertices_ != 4u) return;
    primitive_vertices_ = 0u;
    if (quad_callback_ != nullptr && quad_callback_(quad_context_, quad_)) {
        stats_.triangles_emitted += 2u;
        return;
    }
    EmitTriangle(quad_[0], quad_[1], quad_[2]);
    EmitTriangle(quad_[0], quad_[2], quad_[3]);
}

void GxVertexDecoder::AcceptVertex(const GxVertex& v) noexcept
{
    ++stats_.vertices_decoded;
    const std::uint8_t type = primitive_ & 0xF8u;
    if (type == 0x90u) { // TRIANGLES
        if (primitive_vertices_ == 0u) quad_[0] = v;
        else if (primitive_vertices_ == 1u) quad_[1] = v;
        else if (primitive_vertices_ == 2u) {
            quad_[2] = v;
            EmitTriangle(quad_[0], quad_[1], quad_[2]);
        }
        primitive_vertices_ = static_cast<std::uint8_t>((primitive_vertices_ + 1u) % 3u);
    } else if (type == 0x98u) { // TRIANGLE STRIP
        if (primitive_vertices_ == 0u) { previous2_ = v; primitive_vertices_ = 1u; }
        else if (primitive_vertices_ == 1u) { previous_ = v; primitive_vertices_ = 2u; }
        else {
            if ((strip_triangles_ & 1u) == 0u)
                EmitTriangle(previous2_, previous_, v);
            else
                EmitTriangle(previous_, previous2_, v);
            previous2_ = previous_;
            previous_ = v;
            ++strip_triangles_;
        }
    } else if (type == 0xA0u) { // TRIANGLE FAN
        if (primitive_vertices_ == 0u) { first_ = v; primitive_vertices_ = 1u; }
        else if (primitive_vertices_ == 1u) { previous_ = v; primitive_vertices_ = 2u; }
        else {
            EmitTriangle(first_, previous_, v);
            previous_ = v;
        }
    } else if (type == 0xA8u || type == 0xB0u) { // LINES, LINE STRIP
        if (primitive_vertices_ == 0u) {
            previous_ = v;
            primitive_vertices_ = 1u;
        } else {
            EmitTriangle(previous_, v, v);
            previous_ = v;
            if (type == 0xA8u) primitive_vertices_ = 0u;
        }
    }
}

bool GxVertexDecoder::TileView(GxTileView& view) noexcept
{
    const Attribute& place = attributes_[0];
    const Attribute& texture = attributes_[1];
    if ((primitive_ & 0xF8u) != 0x80u || vertex_size_ != 8u || attribute_count_ != 2u ||
        position_matrix_index_offset_ != 0xFFFFu ||
        place.kind != AttributeKind::Position || place.indexed || place.components != 2u ||
        place.format != 3u || place.offset != 0u ||
        texture.kind != AttributeKind::TexCoord || texture.index != 0u || texture.indexed ||
        texture.components != 2u || texture.format != 3u || texture.offset != 4u)
        return false;
    const std::uint32_t base = (xf_registers_[0x18u] & 0x3Fu) * 4u;
    // The general path reads and checks the matrix; until it has, use that.
    if (base != position_matrix_base_ || !position_matrix_finite_ || !position_matrix_has_data_)
        return false;
    const auto& m = position_matrix_;
    if (m[1] != 0.0f || m[4] != 0.0f || m[8] != 0.0f || m[9] != 0.0f) return false;
    if (!view_.read) ReadView();
    if (!view_.projected || !view_.placed || !view_.orthographic) return false;
    view.position_scale = FixedScale(place.shift);
    view.texture_scale = FixedScale(texture.shift);
    view.scale_x = m[0], view.move_x = m[3];
    view.scale_y = m[5], view.move_y = m[7];
    view.eye_z = m[11];
    for (std::size_t i = 0u; i < 6u; ++i) {
        view.projection[i] = view_.projection[i];
        view.viewport[i] = view_.viewport[i];
    }
    return true;
}

bool GxVertexDecoder::Feed(const std::uint8_t* bytes, std::size_t length,
                           std::size_t draw_offset, bool final_chunk) noexcept
{
    if (!draw_active_ || (bytes == nullptr && length != 0u)) {
        Fail(GxVertexStatus::InvalidDrawSequence); return false;
    }
    if (draw_offset != expected_offset_) {
        Fail(GxVertexStatus::InvalidDrawSequence); return false;
    }
    const std::size_t total_payload = static_cast<std::size_t>(vertex_count_) * vertex_size_;
    if (expected_offset_ > total_payload || length > total_payload - expected_offset_) {
        Fail(GxVertexStatus::VertexPayloadOverflow); return false;
    }
    GxTileView view;
    bool tiles = false, asked = tile_callback_ == nullptr;
    for (std::size_t i = 0u; i < length;) {
        if (vertex_bytes_used_ == 0u && primitive_vertices_ == 0u && length - i >= 32u &&
            (primitive_ & 0xF8u) == 0x80u && tile_callback_ != nullptr) {
            // Asked again after the general path has read a new matrix.
            if (!asked || (!tiles && i != 0u && i <= 32u)) tiles = TileView(view);
            asked = true;
            const std::size_t count = tiles
                ? tile_callback_(tile_context_, bytes + i, (length - i) / 32u, view) : 0u;
            if (count != 0u) {
                i += count * 32u;
                expected_offset_ += count * 32u;
                vertices_seen_ += static_cast<std::uint32_t>(count * 4u);
                stats_.vertices_decoded += count * 4u;
                stats_.triangles_emitted += count * 2u;
                continue;
            }
        }
        // BeginDraw bounds vertex_size_ by the buffer, and length by the draw.
        const std::size_t chunk =
            std::min<std::size_t>(vertex_size_ - vertex_bytes_used_, length - i);
        const std::uint8_t* record = bytes + i;
        if (chunk != vertex_size_) {
            std::memcpy(vertex_bytes_.data() + vertex_bytes_used_, bytes + i, chunk);
            record = vertex_bytes_.data();
        }
        i += chunk;
        vertex_bytes_used_ += chunk;
        expected_offset_ += chunk;
        if (vertex_bytes_used_ == vertex_size_) {
            // Vertices of a quad are decoded where they are used.
            const bool quads = (primitive_ & 0xF8u) == 0x80u;
            GxVertex other;
            GxVertex& vertex = quads ? quad_[primitive_vertices_] : other;
            if (!DecodeVertex(record, vertex)) return false;
            if (quads) AcceptQuadVertex();
            else AcceptVertex(vertex);
            vertex_bytes_used_ = 0u;
            ++vertices_seen_;
        }
    }
    if (final_chunk) {
        const std::size_t total = static_cast<std::size_t>(vertex_count_) * vertex_size_;
        if (expected_offset_ != total || vertex_bytes_used_ != 0u ||
            vertices_seen_ != vertex_count_) {
            Fail(GxVertexStatus::VertexLayoutMismatch); return false;
        }
        draw_active_ = false;
    }
    return status_ == GxVertexStatus::Ok;
}

} // namespace double_rock::gx
