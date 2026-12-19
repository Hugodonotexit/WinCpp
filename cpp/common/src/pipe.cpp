#include <wincpp/pipe.h>

#include <algorithm>
#include <cstring>

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <wil/resource.h>

#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp::pipe {

namespace {

constexpr char kMagic[4] = {'W', 'C', 'P', 'P'};

bool read_all(HANDLE pipe, std::uint8_t* to, std::size_t size) {
    while (size != 0) {
        DWORD got = 0;
        if (!ReadFile(pipe, to, static_cast<DWORD>(std::min<std::size_t>(size, 1U << 16)), &got, nullptr) || got == 0) {
            return false;
        }
        to += got;
        size -= got;
    }
    return true;
}

bool write_all(HANDLE pipe, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        DWORD put = 0;
        if (!WriteFile(pipe, bytes.data(), static_cast<DWORD>(std::min<std::size_t>(bytes.size(), 1U << 16)), &put, nullptr) || put == 0) {
            return false;
        }
        bytes = bytes.subspan(put);
    }
    return true;
}

Result<Frame> read_frame(HANDLE pipe, std::size_t limit) {
    std::vector<std::uint8_t> bytes(kHeaderBytes);
    if (!read_all(pipe, bytes.data(), kHeaderBytes)) {
        return Error{std::wstring(t(Text::pipe_closed))};
    }
    const auto length = payload_length(bytes, limit);
    if (!length) {
        return length.error();
    }
    bytes.resize(kHeaderBytes + length.value());
    if (!read_all(pipe, bytes.data() + kHeaderBytes, length.value())) {
        return Error{std::wstring(t(Text::pipe_closed))};
    }
    return decode(bytes, limit);
}

/// Whether the pipe was made by SYSTEM or by an administrator: a pipe any user could have put in the server's
/// place is not asked.
bool owner_trusted(HANDLE pipe) {
    PSID owner = nullptr;
    wil::unique_hlocal_security_descriptor descriptor;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS || owner == nullptr) {
        return false;
    }
    return IsWellKnownSid(owner, WinLocalSystemSid) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid);
}

} // namespace

std::vector<std::uint8_t> encode(const Frame& frame) {
    std::vector<std::uint8_t> out(kHeaderBytes + frame.payload.size());
    const auto kind = static_cast<std::uint16_t>(frame.kind);
    const auto length = static_cast<std::uint32_t>(frame.payload.size());
    std::memcpy(out.data(), kMagic, 4);
    std::memcpy(out.data() + 4, &kVersion, 2);
    std::memcpy(out.data() + 6, &kind, 2);
    std::memcpy(out.data() + 8, &length, 4);
    if (!frame.payload.empty()) {
        std::memcpy(out.data() + kHeaderBytes, frame.payload.data(), frame.payload.size());
    }
    return out;
}

Result<std::uint32_t> payload_length(std::span<const std::uint8_t> header, std::size_t limit) {
    if (header.size() < kHeaderBytes || std::memcmp(header.data(), kMagic, 4) != 0) {
        return Error{std::wstring(t(Text::pipe_not_message))};
    }
    std::uint16_t version = 0;
    std::uint32_t length = 0;
    std::memcpy(&version, header.data() + 4, 2);
    std::memcpy(&length, header.data() + 8, 4);
    if (version != kVersion) {
        return Error{tf<Text::pipe_bad_version>(version, kVersion)};
    }
    if (length > limit) {
        return Error{std::wstring(t(Text::pipe_too_long))};
    }
    return length;
}

Result<Frame> decode(std::span<const std::uint8_t> bytes, std::size_t limit) {
    const auto length = payload_length(bytes, limit);
    if (!length) {
        return length.error();
    }
    if (bytes.size() != kHeaderBytes + length.value()) {
        return Error{std::wstring(t(Text::pipe_cut_off))};
    }
    std::uint16_t kind = 0;
    std::memcpy(&kind, bytes.data() + 6, 2);
    return Frame{static_cast<Kind>(kind), std::string(reinterpret_cast<const char*>(bytes.data()) + kHeaderBytes, length.value())};
}

std::wstring search_pipe(wchar_t drive) {
    return std::wstring(L"\\\\.\\pipe\\wincpp-search-") + drive;
}

Result<Server> Server::create(const std::wstring& name, std::wstring_view allow_sid) {
    SECURITY_ATTRIBUTES attributes = {sizeof(attributes)};
    wil::unique_hlocal_security_descriptor descriptor;
    if (!allow_sid.empty()) {
        // the text goes into a security description: only a real SID may
        wil::unique_any_psid sid;
        if (!ConvertStringSidToSidW(std::wstring(allow_sid).c_str(), &sid)) {
            return Error{tf<Text::pipe_bad_sid>(allow_sid)};
        }
        const std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;" + std::wstring(allow_sid) + L")";
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
            return Error{tf<Text::pipe_no_access_list>(GetLastError())};
        }
        attributes.lpSecurityDescriptor = descriptor.get();
    }
    // the index names every file on the drive, other users' too: it is answered on this PC only
    const HANDLE made = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1U << 16,
        1U << 16, 0, allow_sid.empty() ? nullptr : &attributes);
    if (made == INVALID_HANDLE_VALUE) {
        return Error{tf<Text::pipe_cannot_create>(name, GetLastError())};
    }
    Server server;
    server.handle_ = made;
    return server;
}

Server::Server(Server&& other) noexcept : handle_(other.handle_) {
    other.handle_ = nullptr;
}

Server& Server::operator=(Server&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
        handle_ = other.handle_;
        other.handle_ = nullptr;
    }
    return *this;
}

Server::~Server() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

bool Server::serve_one(const std::function<Frame(const Frame&)>& answer) {
    if (!ConnectNamedPipe(handle_, nullptr)) {
        const DWORD code = GetLastError();
        if (code != ERROR_PIPE_CONNECTED) {
            DisconnectNamedPipe(handle_);
            return code == ERROR_NO_DATA; // a client that came and went; anything else: the pipe is gone
        }
    }
    const auto request = read_frame(handle_, kMaxRequest);
    Frame reply = request ? answer(request.value()) : Frame{Kind::error, to_utf8(request.error().message)};
    if (reply.payload.size() > kMaxReply) {
        reply = Frame{Kind::error, to_utf8(t(Text::pipe_too_long))};
    }
    if (write_all(handle_, encode(reply))) {
        FlushFileBuffers(handle_); // until the client has read the answer
    }
    DisconnectNamedPipe(handle_);
    return true;
}

Result<std::optional<Frame>> ask(const std::wstring& name, const Frame& request, bool trusted_only) {
    if (request.payload.size() > kMaxRequest) {
        return Error{std::wstring(t(Text::pipe_too_long))};
    }
    wil::unique_hfile opened;
    for (int attempt = 0; attempt < 25 && !opened; ++attempt) {
        // identification only: a server may learn who asks, but cannot act as the asker
        opened.reset(CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (!opened) {
            const DWORD code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND) {
                return std::optional<Frame>{};
            }
            if (code != ERROR_PIPE_BUSY) {
                return Error{tf<Text::pipe_cannot_open>(name, code)};
            }
            WaitNamedPipeW(name.c_str(), 200); // another client is being answered
        }
    }
    if (!opened) {
        return Error{std::wstring(t(Text::pipe_busy))};
    }
    if (trusted_only && !owner_trusted(opened.get())) {
        return Error{tf<Text::pipe_untrusted>(name)};
    }
    if (!write_all(opened.get(), encode(request))) {
        return Error{tf<Text::pipe_cannot_open>(name, GetLastError())};
    }
    auto reply = read_frame(opened.get(), kMaxReply);
    if (!reply) {
        return reply.error();
    }
    return std::optional<Frame>(std::move(reply.value()));
}

} // namespace wincpp::pipe
