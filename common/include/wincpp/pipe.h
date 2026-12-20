// The one way WinCpp's programs talk to each other: a named pipe carrying frames with a version field. A frame is
// a 12-byte header (magic, version, kind, payload length) and a UTF-8 payload. A program that meets a version it
// does not know says so instead of guessing.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::pipe {

inline constexpr std::uint16_t kVersion = 1;
inline constexpr std::size_t kHeaderBytes = 12;
inline constexpr std::size_t kMaxRequest = 4096, kMaxReply = 4U << 20; // payload bytes

enum class Kind : std::uint16_t {
    search = 1,  // payload: the typed text
    list = 2,    // payload: content::list_request(); the answer names the files, it does not read them
    reply = 100, // payload: what was asked for
    error = 101, // payload: why not, for a person
};

struct Frame {
    Kind kind = Kind::error;
    std::string payload;
    bool operator==(const Frame&) const = default;
};

std::vector<std::uint8_t> encode(const Frame& frame);
/// The payload length a header announces. An error for a wrong magic, an unknown version or a length over `limit`.
Result<std::uint32_t> payload_length(std::span<const std::uint8_t> header, std::size_t limit);
/// A whole frame: header and exactly its payload.
Result<Frame> decode(std::span<const std::uint8_t> bytes, std::size_t limit);

/// "\\.\pipe\wincpp-search-C" for the search server of a drive.
std::wstring search_pipe(wchar_t drive);

// ---- Windows side ----

/// One pipe that serves one client at a time, on this PC only (remote clients are refused).
class Server {
public:
    /// `allow_sid`: besides SYSTEM and administrators, only this user may ask (the SYSTEM service names the
    /// signed-in user). Empty: Windows' default, which lets the pipe's owner and administrators ask.
    /// Fails when a server of that name already runs.
    static Result<Server> create(const std::wstring& name, std::wstring_view allow_sid);
    Server(Server&& other) noexcept;
    Server& operator=(Server&& other) noexcept;
    ~Server();

    /// Waits for a client, reads its request, sends what `answer` returns. False when the pipe is broken for good.
    /// A request that is no valid frame gets an error frame back.
    bool serve_one(const std::function<Frame(const Frame&)>& answer);

private:
    Server() = default;
    void* handle_ = nullptr;
};

/// Sends a request and reads the answer. Nothing: no server there (not an error for a caller that tries several).
/// With `trusted_only` the answer of a pipe that an unprivileged user made is refused: only one owned by SYSTEM
/// or by administrators can hold the real index.
Result<std::optional<Frame>> ask(const std::wstring& name, const Frame& request, bool trusted_only);

} // namespace wincpp::pipe
