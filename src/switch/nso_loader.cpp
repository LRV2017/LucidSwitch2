#include "lucid/switch/nso_loader.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace lucid::switchfmt {
namespace {

constexpr std::uint64_t MaximumGuestVirtualAddress = 1ULL << 48U;
constexpr std::uint32_t NsoZstdFlag = 1U << 7U;

void set_error(std::string* error, const char* message) {
    if (error != nullptr) *error = message;
}

bool checked_add(const std::uint64_t left, const std::uint64_t right,
                 std::uint64_t& result) noexcept {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) return false;
    result = left + right;
    return true;
}

class Sha256 final {
public:
    void update(const std::span<const std::uint8_t> input) noexcept {
        total_bytes_ += static_cast<std::uint64_t>(input.size());
        std::size_t cursor = 0U;
        while (cursor < input.size()) {
            const std::size_t amount =
                std::min(buffer_.size() - buffer_size_, input.size() - cursor);
            std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(cursor),
                amount, buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_size_));
            cursor += amount;
            buffer_size_ += amount;
            if (buffer_size_ == buffer_.size()) {
                transform(buffer_);
                buffer_size_ = 0U;
            }
        }
    }

    [[nodiscard]] std::array<std::uint8_t, 32U> finish() noexcept {
        const std::uint64_t total_bits = total_bytes_ * 8U;
        buffer_[buffer_size_++] = 0x80U;
        if (buffer_size_ > 56U) {
            std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_size_),
                      buffer_.end(), 0U);
            transform(buffer_);
            buffer_size_ = 0U;
        }
        std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(buffer_size_),
                  buffer_.begin() + 56, 0U);
        for (std::size_t index = 0U; index < 8U; ++index) {
            const unsigned shift = static_cast<unsigned>((7U - index) * 8U);
            buffer_[56U + index] =
                static_cast<std::uint8_t>((total_bits >> shift) & 0xFFU);
        }
        transform(buffer_);

        std::array<std::uint8_t, 32U> digest{};
        for (std::size_t word = 0U; word < state_.size(); ++word) {
            for (std::size_t byte = 0U; byte < 4U; ++byte) {
                const unsigned shift = static_cast<unsigned>((3U - byte) * 8U);
                digest[word * 4U + byte] =
                    static_cast<std::uint8_t>((state_[word] >> shift) & 0xFFU);
            }
        }
        return digest;
    }

private:
    static constexpr std::array<std::uint32_t, 64U> RoundConstants{
        0x428A2F98U,0x71374491U,0xB5C0FBCFU,0xE9B5DBA5U,
        0x3956C25BU,0x59F111F1U,0x923F82A4U,0xAB1C5ED5U,
        0xD807AA98U,0x12835B01U,0x243185BEU,0x550C7DC3U,
        0x72BE5D74U,0x80DEB1FEU,0x9BDC06A7U,0xC19BF174U,
        0xE49B69C1U,0xEFBE4786U,0x0FC19DC6U,0x240CA1CCU,
        0x2DE92C6FU,0x4A7484AAU,0x5CB0A9DCU,0x76F988DAU,
        0x983E5152U,0xA831C66DU,0xB00327C8U,0xBF597FC7U,
        0xC6E00BF3U,0xD5A79147U,0x06CA6351U,0x14292967U,
        0x27B70A85U,0x2E1B2138U,0x4D2C6DFCU,0x53380D13U,
        0x650A7354U,0x766A0ABBU,0x81C2C92EU,0x92722C85U,
        0xA2BFE8A1U,0xA81A664BU,0xC24B8B70U,0xC76C51A3U,
        0xD192E819U,0xD6990624U,0xF40E3585U,0x106AA070U,
        0x19A4C116U,0x1E376C08U,0x2748774CU,0x34B0BCB5U,
        0x391C0CB3U,0x4ED8AA4AU,0x5B9CCA4FU,0x682E6FF3U,
        0x748F82EEU,0x78A5636FU,0x84C87814U,0x8CC70208U,
        0x90BEFFFAU,0xA4506CEBU,0xBEF9A3F7U,0xC67178F2U
    };

    void transform(const std::array<std::uint8_t, 64U>& block) noexcept {
        std::array<std::uint32_t, 64U> words{};
        for (std::size_t index = 0U; index < 16U; ++index) {
            const std::size_t offset = index * 4U;
            words[index] =
                (static_cast<std::uint32_t>(block[offset]) << 24U) |
                (static_cast<std::uint32_t>(block[offset + 1U]) << 16U) |
                (static_cast<std::uint32_t>(block[offset + 2U]) << 8U) |
                static_cast<std::uint32_t>(block[offset + 3U]);
        }
        for (std::size_t index = 16U; index < words.size(); ++index) {
            const std::uint32_t x = words[index - 15U];
            const std::uint32_t y = words[index - 2U];
            const std::uint32_t sigma0 =
                std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3U);
            const std::uint32_t sigma1 =
                std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10U);
            words[index] = words[index - 16U] + sigma0 +
                words[index - 7U] + sigma1;
        }

        std::uint32_t a = state_[0];
        std::uint32_t b = state_[1];
        std::uint32_t c = state_[2];
        std::uint32_t d = state_[3];
        std::uint32_t e = state_[4];
        std::uint32_t f = state_[5];
        std::uint32_t g = state_[6];
        std::uint32_t h = state_[7];
        for (std::size_t index = 0U; index < words.size(); ++index) {
            const std::uint32_t sum1 =
                std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
            const std::uint32_t choose = (e & f) ^ ((~e) & g);
            const std::uint32_t temporary1 =
                h + sum1 + choose + RoundConstants[index] + words[index];
            const std::uint32_t sum0 =
                std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
            const std::uint32_t majority =
                (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temporary2 = sum0 + majority;

            h = g;
            g = f;
            f = e;
            e = d + temporary1;
            d = c;
            c = b;
            b = a;
            a = temporary1 + temporary2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<std::uint32_t, 8U> state_{
        0x6A09E667U,0xBB67AE85U,0x3C6EF372U,0xA54FF53AU,
        0x510E527FU,0x9B05688CU,0x1F83D9ABU,0x5BE0CD19U
    };
    std::array<std::uint8_t, 64U> buffer_{};
    std::size_t buffer_size_{};
    std::uint64_t total_bytes_{};
};

std::array<std::uint8_t, 32U> calculate_sha256(
    const std::span<const std::uint8_t> bytes) noexcept {
    Sha256 hash;
    hash.update(bytes);
    return hash.finish();
}

bool read_lz4_length(const std::span<const std::uint8_t> input,
                     std::size_t& cursor, std::size_t& length) noexcept {
    while (cursor < input.size()) {
        const std::uint8_t extension = input[cursor++];
        if (extension > std::numeric_limits<std::size_t>::max() - length)
            return false;
        length += extension;
        if (extension != 255U) return true;
    }
    return false;
}

bool decompress_lz4_block(
    const std::span<const std::uint8_t> input,
    const std::size_t expected_size,
    std::vector<std::uint8_t>& output,
    std::string* error) {
    output.clear();
    try {
        output.reserve(expected_size);
        std::size_t cursor = 0U;
        while (cursor < input.size()) {
            const std::uint8_t token = input[cursor++];
            std::size_t literal_length = static_cast<std::size_t>(token >> 4U);
            if (literal_length == 15U &&
                !read_lz4_length(input, cursor, literal_length)) {
                set_error(error, "The NSO LZ4 literal-length extension is truncated or overflows.");
                return false;
            }
            if (literal_length > input.size() - cursor ||
                literal_length > expected_size - output.size()) {
                set_error(error, "The NSO LZ4 literal run exceeds its input or output range.");
                return false;
            }
            output.insert(output.end(),
                input.begin() + static_cast<std::ptrdiff_t>(cursor),
                input.begin() + static_cast<std::ptrdiff_t>(cursor + literal_length));
            cursor += literal_length;

            if (cursor == input.size()) break;
            if (input.size() - cursor < 2U) {
                set_error(error, "The NSO LZ4 match offset is truncated.");
                return false;
            }
            const std::size_t match_offset =
                static_cast<std::size_t>(input[cursor]) |
                (static_cast<std::size_t>(input[cursor + 1U]) << 8U);
            cursor += 2U;
            if (match_offset == 0U || match_offset > output.size()) {
                set_error(error, "The NSO LZ4 match offset is invalid.");
                return false;
            }

            std::size_t match_length = static_cast<std::size_t>(token & 0x0FU);
            if (match_length == 15U &&
                !read_lz4_length(input, cursor, match_length)) {
                set_error(error, "The NSO LZ4 match-length extension is truncated or overflows.");
                return false;
            }
            if (match_length > std::numeric_limits<std::size_t>::max() - 4U) {
                set_error(error, "The NSO LZ4 match length overflows.");
                return false;
            }
            match_length += 4U;
            if (match_length > expected_size - output.size()) {
                set_error(error, "The NSO LZ4 match exceeds the decompressed segment size.");
                return false;
            }
            for (std::size_t index = 0U; index < match_length; ++index) {
                output.push_back(output[output.size() - match_offset]);
            }
        }
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to decompress an NSO segment.");
        return false;
    }

    if (output.size() != expected_size) {
        set_error(error, "The NSO LZ4 block did not produce the declared segment size.");
        return false;
    }
    return true;
}

bool decode_segment(
    const std::span<const std::uint8_t> image,
    const SegmentInfo& segment,
    const std::array<std::uint8_t, 32U>& expected_hash,
    const bool zstd_compression,
    std::vector<std::uint8_t>& decoded,
    std::string* error) {
    if (segment.memory_size > MaximumSegmentSize ||
        segment.stored_size > MaximumSegmentSize ||
        segment.file_offset > image.size() ||
        segment.stored_size > image.size() - segment.file_offset) {
        set_error(error, "An NSO segment is outside its validated input or memory budget.");
        return false;
    }
    const auto stored = image.subspan(segment.file_offset, segment.stored_size);
    if (segment.compressed) {
        if (zstd_compression) {
            set_error(error, "NSO ZBIC/Zstandard compression is not supported by this loader.");
            return false;
        }
        if (!decompress_lz4_block(stored, segment.memory_size, decoded, error))
            return false;
    } else {
        if (segment.stored_size != segment.memory_size) {
            set_error(error, "An uncompressed NSO segment has mismatched stored and memory sizes.");
            return false;
        }
        try {
            decoded.assign(stored.begin(), stored.end());
        } catch (const std::bad_alloc&) {
            set_error(error, "Not enough host memory to copy an NSO segment.");
            return false;
        }
    }

    if (segment.hash_required) {
        const auto actual_hash = calculate_sha256(decoded);
        if (actual_hash != expected_hash) {
            set_error(error, "An NSO segment failed its required SHA-256 integrity check.");
            return false;
        }
    }
    return true;
}

} // namespace

bool NsoLoader::load(
    const std::span<const std::uint8_t> image,
    core::MemoryBus& memory,
    const std::uint64_t image_base,
    const std::uint64_t entry_offset,
    NsoLoadInfo& info,
    std::string* error) const {
    info = {};
    if ((image_base & 0xFFFU) != 0U ||
        image_base >= MaximumGuestVirtualAddress) {
        set_error(error, "The NSO image base must be 4 KiB aligned and inside the 48-bit guest address range.");
        return false;
    }

    ExecutableInfo executable{};
    if (!inspect_executable(image, executable, error)) return false;
    if (executable.format != ExecutableFormat::Nso0) {
        set_error(error, "The NSO loader accepts NSO0 images only.");
        return false;
    }

    const auto& text = executable.segments[0];
    if (text.memory_size == 0U ||
        (entry_offset & 3U) != 0U ||
        entry_offset < text.memory_offset ||
        entry_offset - text.memory_offset >= text.memory_size) {
        set_error(error, "The supplied NSO entry offset must be aligned inside the text segment.");
        return false;
    }

    std::uint64_t image_memory_bytes = executable.bss_size;
    for (const auto& segment : executable.segments) {
        if (segment.memory_size > MaximumMemoryImageSize ||
            image_memory_bytes > MaximumMemoryImageSize - segment.memory_size) {
            set_error(error, "The NSO segments and BSS exceed the 512 MiB loader budget.");
            return false;
        }
        image_memory_bytes += segment.memory_size;
    }
    std::uint64_t bss_begin_offset = 0U;
    std::uint64_t bss_end_offset = 0U;
    if (!checked_add(executable.segments[2].memory_offset,
                     executable.segments[2].memory_size, bss_begin_offset) ||
        !checked_add(bss_begin_offset, executable.bss_size, bss_end_offset) ||
        bss_end_offset > MaximumMemoryImageSize) {
        set_error(error, "The NSO BSS range overflows the bounded image address space.");
        return false;
    }
    if (executable.bss_size != 0U) {
        for (const auto& segment : executable.segments) {
            const std::uint64_t segment_begin = segment.memory_offset;
            const std::uint64_t segment_end =
                segment_begin + segment.memory_size;
            if (segment.memory_size != 0U &&
                segment_begin < bss_end_offset &&
                bss_begin_offset < segment_end) {
                set_error(error, "The NSO BSS range overlaps a loadable segment.");
                return false;
            }
        }
    }
    std::uint64_t guest_end = 0U;
    if (!checked_add(image_base, bss_end_offset, guest_end) ||
        guest_end > MaximumGuestVirtualAddress) {
        set_error(error, "The NSO image exceeds the 48-bit guest address range.");
        return false;
    }

    std::array<std::vector<std::uint8_t>, 3U> decoded_segments{};
    for (std::size_t index = 0U; index < executable.segments.size(); ++index) {
        if (!decode_segment(image, executable.segments[index],
                executable.segment_hashes[index],
                executable.uses_zstd_compression,
                decoded_segments[index], error)) return false;
    }

    NsoLoadInfo candidate{};
    candidate.image_base = image_base;
    candidate.entry_point = image_base + entry_offset;
    candidate.image_memory_bytes = image_memory_bytes;
    candidate.execute_only = (executable.flags & (1U << 6U)) != 0U;

    const auto rollback = [&]() {
        for (std::size_t index = candidate.mapped_region_count; index > 0U; --index) {
            const auto& region = candidate.mapped_regions[index - 1U];
            (void)memory.unmap_region(region.address, region.size);
        }
        candidate.mapped_region_count = 0U;
    };
    const auto map_segment = [&](const SegmentInfo& segment,
                                 const std::vector<std::uint8_t>& bytes,
                                 const core::MemoryPermission final_permissions,
                                 const std::uint64_t& address,
                                 std::string* local_error) -> bool {
        if (segment.memory_size == 0U) return true;
        if (candidate.mapped_region_count >= candidate.mapped_regions.size()) {
            set_error(local_error, "The NSO loader exhausted its mapped-region slots.");
            return false;
        }
        const auto length = static_cast<std::size_t>(segment.memory_size);
        if (!memory.map_region(address, length, local_error,
                core::MemoryPermission::ReadWrite)) return false;
        candidate.mapped_regions[candidate.mapped_region_count++] =
            NsoMappedRegion{address, length};
        if (!memory.write(address, bytes, local_error) ||
            !memory.protect_region(address, length, final_permissions, local_error))
            return false;
        ++candidate.loaded_segments;
        return true;
    };

    for (std::size_t index = 0U; index < executable.segments.size(); ++index) {
        const SegmentInfo& segment = executable.segments[index];
        std::uint64_t address = 0U;
        if (!checked_add(image_base, segment.memory_offset, address) ||
            address >= MaximumGuestVirtualAddress ||
            segment.memory_size > MaximumGuestVirtualAddress - address) {
            rollback();
            set_error(error, "An NSO segment address overflows the guest virtual address space.");
            return false;
        }

        core::MemoryPermission permissions = core::MemoryPermission::ReadWrite;
        if (index == 0U) {
            permissions = candidate.execute_only
                ? core::MemoryPermission::Execute
                : core::MemoryPermission::Read | core::MemoryPermission::Execute;
            candidate.text_address = address;
        } else if (index == 1U) {
            permissions = core::MemoryPermission::Read;
            candidate.rodata_address = address;
        } else {
            candidate.data_address = address;
        }

        if (!map_segment(segment, decoded_segments[index], permissions,
                         address, error)) {
            rollback();
            return false;
        }
    }

    if (executable.bss_size != 0U) {
        if (candidate.mapped_region_count >= candidate.mapped_regions.size()) {
            rollback();
            set_error(error, "The NSO loader exhausted its mapped-region slots.");
            return false;
        }
        std::uint64_t bss_address = 0U;
        if (!checked_add(image_base, bss_begin_offset, bss_address) ||
            !memory.map_region(bss_address,
                static_cast<std::size_t>(executable.bss_size), error,
                core::MemoryPermission::ReadWrite)) {
            rollback();
            if (error != nullptr && error->empty())
                set_error(error, "Could not map the NSO BSS range.");
            return false;
        }
        candidate.bss_address = bss_address;
        candidate.mapped_regions[candidate.mapped_region_count++] =
            NsoMappedRegion{bss_address,
                static_cast<std::size_t>(executable.bss_size)};
    }

    info = candidate;
    return true;
}

bool NsoLoader::unload(
    core::MemoryBus& memory, NsoLoadInfo& info, std::string* error) const noexcept {
    bool success = true;
    for (std::size_t index = info.mapped_region_count; index > 0U; --index) {
        const auto& region = info.mapped_regions[index - 1U];
        if (!memory.unmap_region(region.address, region.size, error))
            success = false;
    }
    info = {};
    return success;
}

} // namespace lucid::switchfmt
