// Reading the MFT off a live volume. The parsing is in mft.cpp.
#include <wincpp/mft.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

#include <windows.h>
#include <winioctl.h>

#include <wil/resource.h>

#include <wincpp/text.h>

namespace wincpp::mft {

Result<Records> scan(wchar_t drive, ScanStats* stats) {
    const std::wstring path = std::wstring(LR"(\\.\)") + drive + L':';
    const wil::unique_hfile volume(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!volume) {
        const DWORD code = GetLastError();
        return Error{tf<Text::mft_open_failed>(drive, code)};
    }
    NTFS_VOLUME_DATA_BUFFER data = {};
    DWORD got = 0;
    if (!DeviceIoControl(volume.get(), FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &data, sizeof(data), &got, nullptr)) {
        const DWORD code = GetLastError();
        return Error{tf<Text::mft_not_ntfs>(drive, code)};
    }
    const std::size_t record_size = data.BytesPerFileRecordSegment;
    const std::uint64_t cluster = data.BytesPerCluster;
    if (record_size < 512 || record_size > (1u << 16) || cluster == 0) {
        return Error{tf<Text::mft_record_size>(record_size)};
    }

    // Record 0 is $MFT itself: its data runs say where the whole table lives, then we read it in big chunks.
    const std::size_t header = offsetof(NTFS_FILE_RECORD_OUTPUT_BUFFER, FileRecordBuffer);
    std::vector<std::uint8_t> first(header + record_size);
    NTFS_FILE_RECORD_INPUT_BUFFER which = {};
    if (!DeviceIoControl(volume.get(), FSCTL_GET_NTFS_FILE_RECORD, &which, sizeof(which), first.data(), static_cast<DWORD>(first.size()), &got, nullptr)) {
        const DWORD code = GetLastError();
        return Error{tf<Text::mft_read_record0>(code)};
    }
    // the ioctl hands back a record with the fixups already undone (the raw reads below do not)
    const auto runs = data_runs(std::span<const std::uint8_t>(first).subspan(header));
    if (!runs) {
        return Error{std::wstring(t(Text::mft_no_data_runs))};
    }

    std::uint64_t left = static_cast<std::uint64_t>(data.MftValidDataLength.QuadPart); // bytes of the table still to read
    Records records;
    records.reserve(static_cast<std::size_t>(left / record_size / 2));
    constexpr std::size_t kChunk = 4u << 20;
    std::vector<std::uint8_t> buffer(kChunk + record_size);
    std::size_t have = 0; // bytes of a record that started in the previous chunk or run
    std::uint32_t index = 0;
    ScanStats seen;

    // parses the whole records in buffer[0 .. have + added) and keeps the rest for the next call
    const auto consume = [&](std::size_t added) {
        const std::size_t total = have + added;
        std::size_t at = 0;
        for (; at + record_size <= total; at += record_size) {
            const std::span<std::uint8_t> slot(buffer.data() + at, record_size);
            ++seen.slots;
            seen.with_magic += std::memcmp(slot.data(), "FILE", 4) == 0 ? 1u : 0u;
            if (auto parsed = parse_record(slot)) {
                merge(records, parsed->base == 0 ? index : static_cast<std::uint32_t>(parsed->base), std::move(parsed->record));
            }
            ++index;
        }
        have = total - at;
        std::memmove(buffer.data(), buffer.data() + at, have);
    };

    for (const Run& run : *runs) {
        if (run.clusters > UINT64_MAX / cluster) {
            return Error{std::wstring(t(Text::mft_no_data_runs))};
        }
        std::uint64_t length = std::min(run.clusters * cluster, left);
        left -= length;
        const bool sparse = run.lcn == 0;
        LARGE_INTEGER position = {};
        position.QuadPart = static_cast<LONGLONG>(run.lcn * cluster);
        if (!sparse && !SetFilePointerEx(volume.get(), position, nullptr, FILE_BEGIN)) {
            const DWORD code = GetLastError();
            return Error{tf<Text::mft_read_failed>(position.QuadPart, code)};
        }
        while (length > 0) {
            const std::size_t want = static_cast<std::size_t>(std::min<std::uint64_t>(length, kChunk));
            if (sparse) {
                std::memset(buffer.data() + have, 0, want); // a hole: empty slots, but they still count
            } else {
                DWORD read = 0;
                if (!ReadFile(volume.get(), buffer.data() + have, static_cast<DWORD>(want), &read, nullptr) || read != want) {
                    const DWORD code = GetLastError();
                    return Error{tf<Text::mft_read_failed>(position.QuadPart, code)};
                }
                position.QuadPart += static_cast<LONGLONG>(want);
            }
            consume(want);
            length -= want;
        }
    }
    // no $FILE_NAME anywhere (its attribute list pointed at a record we never saw)
    std::erase_if(records, [](const auto& item) { return item.second.name.empty(); });
    if (stats != nullptr) {
        *stats = seen;
    }
    return records;
}

} // namespace wincpp::mft
