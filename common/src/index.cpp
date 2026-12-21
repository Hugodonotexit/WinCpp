#include <wincpp/index.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>

#include <windows.h>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace wincpp::index {

namespace {

template <typename T>
T read_le(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
    T value{};
    std::memcpy(&value, bytes.data() + at, sizeof(T)); // callers check the bounds
    return value;
}

template <typename T>
void put_le(std::vector<std::uint8_t>& out, T value) {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(T));
}

bool is_ascii(std::string_view text) noexcept {
    return std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 128; });
}

char ascii_lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
}

/// What a name holds beyond plain ASCII. kOdd: one of the two letters outside ASCII whose small form is inside it,
/// the Kelvin sign (k) and the dotted capital I (i). Only such a name can hold an ASCII word that its bytes do not show.
constexpr std::uint16_t kHigh = 1, kOdd = 2;
std::uint16_t kind_of(std::string_view name) noexcept {
    std::uint16_t kind = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const auto c = static_cast<unsigned char>(name[i]);
        if (c < 0x80) {
            continue;
        }
        kind |= kHigh;
        const auto next = [&name, i](std::size_t k) { return i + k < name.size() ? static_cast<unsigned char>(name[i + k]) : 0; };
        if ((c == 0xC4 && next(1) == 0xB0) || (c == 0xE2 && next(1) == 0x84 && next(2) == 0xAA)) {
            kind |= kOdd;
        }
    }
    return kind;
}

/// Whether `text` holds `word`, A to Z counting as a to z and every other byte as itself. `word` is lower case.
/// Names are compared millions of times per question: sixteen places at once, and nothing is allocated.
bool holds(std::string_view text, std::string_view word) noexcept {
    const std::size_t n = text.size(), m = word.size();
    if (m == 0) {
        return true;
    }
    if (m > n) {
        return false;
    }
    const char* p = text.data();
    const auto same = [p, m, word](std::size_t at) {
        for (std::size_t k = 0; k < m; ++k) {
            if (ascii_lower(p[at + k]) != word[k]) {
                return false;
            }
        }
        return true;
    };
    std::size_t i = 0;
#if defined(_M_X64) || defined(__x86_64__)
    // the places where the word's first and last byte both fit, whatever their case, are looked at closely
    const __m128i small = _mm_set1_epi8(0x20);
    const __m128i first = _mm_set1_epi8(static_cast<char>(word.front() | 0x20)), last = _mm_set1_epi8(static_cast<char>(word.back() | 0x20));
    for (; i + m + 15 <= n; i += 16) {
        const __m128i a = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i)), small);
        const __m128i b = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + m - 1)), small);
        auto places = static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(a, first), _mm_cmpeq_epi8(b, last))));
        for (; places != 0; places &= places - 1) {
            if (same(i + static_cast<std::size_t>(std::countr_zero(places)))) {
                return true;
            }
        }
    }
#endif
    for (; i + m <= n; ++i) {
        if (ascii_lower(p[i]) == word[0] && same(i)) {
            return true;
        }
    }
    return false;
}

constexpr std::size_t kSlack = 32; // bytes after a name that holds_in_row() may read

#if defined(_M_X64) || defined(__x86_64__)
/// The same for a name with at least kSlack readable bytes after it, as nearly every name in the index has (the
/// next names follow it): no name is too short for the wide comparison, and what lies past the name is masked
/// away. 32 places at once where the processor has AVX2, asked once; 16 otherwise.
bool holds_wide(const char* p, std::size_t n, std::string_view word) noexcept {
    const std::size_t m = word.size(), places_in_all = n - m + 1;
    bool found = false;
    const __m256i small = _mm256_set1_epi8(0x20);
    const __m256i first = _mm256_set1_epi8(static_cast<char>(word.front() | 0x20)), last = _mm256_set1_epi8(static_cast<char>(word.back() | 0x20));
    for (std::size_t i = 0; i < places_in_all && !found; i += 32) {
        const __m256i a = _mm256_or_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i)), small);
        const __m256i b = _mm256_or_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + i + m - 1)), small);
        auto places = static_cast<std::uint32_t>(_mm256_movemask_epi8(_mm256_and_si256(_mm256_cmpeq_epi8(a, first), _mm256_cmpeq_epi8(b, last))));
        if (places_in_all - i < 32) {
            places &= (1U << (places_in_all - i)) - 1; // not past the name's last place
        }
        for (; places != 0 && !found; places &= places - 1) {
            const std::size_t at = i + static_cast<std::size_t>(std::countr_zero(places));
            found = true;
            for (std::size_t k = 0; k < m; ++k) {
                if (ascii_lower(p[at + k]) != word[k]) {
                    found = false;
                    break;
                }
            }
        }
    }
    _mm256_zeroupper(); // the rest of the program is not compiled for these registers
    return found;
}

bool holds_narrow(const char* p, std::size_t n, std::string_view word) noexcept {
    const std::size_t m = word.size(), places_in_all = n - m + 1;
    const __m128i small = _mm_set1_epi8(0x20);
    const __m128i first = _mm_set1_epi8(static_cast<char>(word.front() | 0x20)), last = _mm_set1_epi8(static_cast<char>(word.back() | 0x20));
    for (std::size_t i = 0; i < places_in_all; i += 16) {
        const __m128i a = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i)), small);
        const __m128i b = _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i + m - 1)), small);
        auto places = static_cast<unsigned>(_mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(a, first), _mm_cmpeq_epi8(b, last))));
        if (places_in_all - i < 16) {
            places &= (1U << (places_in_all - i)) - 1;
        }
        for (; places != 0; places &= places - 1) {
            const std::size_t at = i + static_cast<std::size_t>(std::countr_zero(places));
            bool same = true;
            for (std::size_t k = 0; k < m && same; ++k) {
                same = ascii_lower(p[at + k]) == word[k];
            }
            if (same) {
                return true;
            }
        }
    }
    return false;
}
#endif

/// holds() for a name that has kSlack readable bytes after its end.
bool holds_in_row(std::string_view text, std::string_view word) noexcept {
    if (word.empty()) {
        return true;
    }
    if (word.size() > text.size()) {
        return false;
    }
#if defined(_M_X64) || defined(__x86_64__)
    static const bool wide = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != FALSE;
    return wide ? holds_wide(text.data(), text.size(), word) : holds_narrow(text.data(), text.size(), word);
#else
    return holds(text, word);
#endif
}

/// Threads that stay for the next question: starting fifteen for every question took longer than the looking.
/// Shared by the servers of all drives in a process; the asking thread always does its part itself, so a question
/// is answered also while the others are busy with another drive's.
class Pool {
public:
    explicit Pool(std::size_t workers) {
        for (std::size_t i = 0; i < workers; ++i) {
            threads_.emplace_back([this](std::stop_token stop) { work(stop); });
        }
    }
    ~Pool() {
        for (std::jthread& thread : threads_) {
            thread.request_stop();
        }
        {
            const std::lock_guard guard(lock_);
        }
        wake_.notify_all();
    } // joined by the threads' own destructors

    std::size_t width() const noexcept { return threads_.size() + 1; }

    /// part(0) ... part(parts - 1), each once, on whoever is free; back when all are done.
    template <typename Part>
    void run(std::size_t parts, const Part& part) {
        struct Call : Job {
            const Part& part;
            Call(std::size_t parts, const Part& part) : Job(parts), part(part) {}
            void one(std::size_t i) override { part(i); }
        };
        const auto job = std::make_shared<Call>(parts, part);
        if (parts > 1 && !threads_.empty()) {
            {
                const std::lock_guard guard(lock_);
                jobs_.push_back(job);
            }
            wake_.notify_all();
        }
        while (job->step()) {
        }
        std::unique_lock done(job->lock);
        job->all.wait(done, [&job] { return job->done == job->parts; });
        done.unlock();
        const std::lock_guard guard(lock_);
        std::erase(jobs_, std::shared_ptr<Job>(job));
    }

private:
    struct Job {
        explicit Job(std::size_t parts) : parts(parts) {}
        virtual ~Job() = default;
        virtual void one(std::size_t i) = 0;
        /// Takes the next part and does it; false when none is left to take.
        bool step() {
            const std::size_t i = next.fetch_add(1);
            if (i >= parts) {
                return false;
            }
            one(i);
            const std::lock_guard guard(lock);
            if (++done == parts) {
                all.notify_all();
            }
            return true;
        }
        const std::size_t parts;
        std::atomic<std::size_t> next{0};
        std::size_t done = 0;
        std::mutex lock;
        std::condition_variable all;
    };

    void work(std::stop_token stop) {
        for (;;) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock guard(lock_);
                wake_.wait(guard, [this, &stop] { return stop.stop_requested() || !jobs_.empty(); });
                if (stop.stop_requested()) {
                    return;
                }
                job = jobs_.front();
                if (job->next.load() >= job->parts) {
                    jobs_.pop_front(); // all taken: whoever asked waits only for the parts in work
                    continue;
                }
            }
            while (job->step()) {
            }
        }
    }

    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Job>> jobs_;
    std::vector<std::jthread> threads_;
};

Pool& pool() {
    static Pool made(std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 16) - 1);
    return made;
}

/// Whether every byte belongs to a well-formed UTF-8 sequence: a snapshot's names come back through this before
/// they are trusted.
bool valid_utf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t more = lead < 0x80 ? 0 : (lead >> 5) == 0x6 ? 1 : (lead >> 4) == 0xE ? 2 : (lead >> 3) == 0x1E ? 3 : 4;
        if (more == 4 || text.size() - i <= more) {
            return false; // not a lead byte, or the sequence runs past the end
        }
        for (std::size_t k = 1; k <= more; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) >> 6) != 0x2) {
                return false;
            }
        }
        i += more + 1;
    }
    return true;
}

constexpr std::string_view kStartMenu = "\\start menu\\programs\\";
constexpr std::string_view kJunk[] = {"\\winsxs\\", "\\windowsapps\\"};

/// (group, name match, component store, length): smaller is better.
std::tuple<int, int, int, std::size_t> rank(std::string_view path, std::string_view first_word) {
    const std::string low = lower(path);
    const auto slash = low.rfind('\\');
    const std::string_view name = std::string_view(low).substr(slash == std::string::npos ? 0 : slash + 1);
    const int group = low.ends_with(".lnk") ? (low.find(kStartMenu) != std::string::npos ? 0 : 1) : low.ends_with(".exe") ? 2 : 3;
    const int match = name == first_word ? 0 : name.starts_with(first_word) ? 1 : 2;
    const bool junk = std::any_of(std::begin(kJunk), std::end(kJunk), [&low](std::string_view j) { return low.find(j) != std::string::npos; });
    return {group, match, junk ? 1 : 0, path.size()};
}

constexpr char kMagic[4] = {'W', 'C', 'I', 'X'};
constexpr std::size_t kHeader = 4 + 4 + 5 * 8, kSlotBytes = 12;

} // namespace

std::optional<std::uint64_t> usn_records(std::span<const std::uint8_t> reply, const std::function<void(const Change&)>& each) {
    if (reply.size() < 8) {
        return std::nullopt;
    }
    constexpr std::size_t kFixed = 60; // a USN_RECORD_V2 up to its name
    std::size_t at = 8;
    while (reply.size() - at >= kFixed) {
        const std::span<const std::uint8_t> record = reply.subspan(at);
        const auto length = read_le<std::uint32_t>(record, 0);
        if (length < kFixed || length > record.size() || read_le<std::uint16_t>(record, 4) != 2) {
            break; // only version 2 (NTFS), and only whole records
        }
        const std::size_t name_bytes = read_le<std::uint16_t>(record, 56), name_at = read_le<std::uint16_t>(record, 58);
        if (name_at < kFixed || name_at + name_bytes > length || name_bytes % 2 != 0) {
            break;
        }
        std::wstring name(name_bytes / 2, L'\0');
        std::memcpy(name.data(), record.data() + name_at, name_bytes);
        each(Change{read_le<std::uint64_t>(record, 8), read_le<std::uint64_t>(record, 16), read_le<std::uint32_t>(record, 40), to_utf8(name)});
        at += length;
    }
    return read_le<std::uint64_t>(reply, 0);
}

void Index::insert(std::uint64_t file, std::uint64_t parent, std::string_view name) {
    const auto record = static_cast<std::size_t>(file & kRecordMask);
    if (record >= kMaxRecords || name.empty() || name.size() > UINT16_MAX || names_.size() + name.size() > UINT32_MAX) {
        return;
    }
    if (record >= slots_.size()) {
        if (record >= slots_.capacity()) {
            slots_.reserve(record + 1 + (1U << 16)); // in fixed steps: doubling would double the whole index after shrink()
        }
        slots_.resize(record + 1);
    }
    Slot& slot = slots_[record];
    if (slot.length != 0) {
        garbage_ += slot.length;
    } else {
        ++live_;
    }
    if (names_.capacity() - names_.size() < name.size()) {
        names_.reserve(names_.size() + std::max<std::size_t>(name.size(), 1U << 20));
    }
    slot = {static_cast<std::uint32_t>(parent & kRecordMask), static_cast<std::uint32_t>(names_.size()), static_cast<std::uint16_t>(name.size()), kind_of(name)};
    names_.append(name);
    if (garbage_ > (2U << 20) && garbage_ * 8 > names_.size()) { // dead names are kept until they are an eighth
        compact();
    }
}

void Index::remove(std::uint64_t file) {
    const auto record = static_cast<std::size_t>(file & kRecordMask);
    if (record < slots_.size() && slots_[record].length != 0) {
        garbage_ += slots_[record].length;
        slots_[record].length = 0;
        --live_;
    }
}

void Index::apply(const Change& change) {
    if ((change.reason & kReasonDelete) != 0) {
        remove(change.file);
    } else {
        insert(change.file, change.parent, change.name);
    }
}

std::optional<Index::Entry> Index::get(std::uint32_t record) const noexcept {
    if (record >= slots_.size() || slots_[record].length == 0) {
        return std::nullopt;
    }
    return Entry{slots_[record].parent, name_of(slots_[record])};
}

std::string Index::path(std::uint32_t record, char drive) const {
    std::vector<std::string_view> parts;
    for (auto entry = get(record); entry && parts.size() <= 256; entry = get(record)) {
        if (entry->parent == record) {
            break; // the drive's root is its own parent, and its name (".") is not part of a path
        }
        parts.push_back(entry->name);
        record = entry->parent;
    }
    std::string out{drive, ':'};
    for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
        out += '\\';
        out += *part;
    }
    return parts.empty() ? out + '\\' : out;
}

Hits Index::query(std::span<const std::string> words, char drive) const {
    Hits out;
    if (words.empty() || slots_.empty()) {
        return out;
    }
    // (not a shortcut or program, name match, name length, record): the best candidates before any path is built
    using Candidate = std::tuple<int, int, std::size_t, std::uint32_t>;
    std::vector<bool> plain; // per word: ASCII, which a name's bytes show without making it lower case first
    for (const std::string& word : words) {
        plain.push_back(is_ascii(word));
    }
    const auto matches = [this, &words, &plain](const Slot& slot) {
        const std::string_view name = name_of(slot);
        // all but the last names of the row have the next names after them: those may be read into
        const bool in_row = static_cast<std::size_t>(slot.offset) + slot.length + kSlack <= names_.size();
        for (std::size_t w = 0; w < words.size(); ++w) {
            if (plain[w] ? (in_row ? holds_in_row(name, words[w]) : holds(name, words[w])) : false) {
                continue;
            }
            // the slow way, for the few names it can still be true of
            if ((slot.kind & (plain[w] ? kOdd : kHigh)) == 0 || lower(name).find(words[w]) == std::string::npos) {
                return false;
            }
        }
        return true;
    };
    const auto ends = [](std::string_view name, std::string_view tail) {
        return name.size() >= tail.size() && holds(name.substr(name.size() - tail.size()), tail);
    };
    const std::size_t threads = pool().width();
    const std::size_t chunk = std::max<std::size_t>((slots_.size() + threads - 1) / threads, 1);
    constexpr std::size_t kCandidates = 1000; // ties beyond the best thousand are cut in no particular order
    std::vector<std::vector<Candidate>> found(threads);
    std::vector<std::size_t> counts(threads, 0);
    const auto look = [this, chunk, &words, &found, &counts, &matches, &ends](std::size_t t) {
        const std::size_t end = std::min(slots_.size(), (t + 1) * chunk);
        std::vector<Candidate> mine; // not found[t] itself: the workers' lists lie side by side in memory
        for (std::size_t i = t * chunk; i < end; ++i) {
            const Slot& slot = slots_[i];
            if (slot.length == 0 || !matches(slot)) {
                continue;
            }
            const std::string_view name = name_of(slot);
            if ((slot.kind & kHigh) == 0) { // the usual name: ranked as it stands
                const bool app = ends(name, ".lnk") || ends(name, ".exe");
                const bool starts = name.size() >= words[0].size() && holds(name.substr(0, words[0].size()), words[0]);
                mine.emplace_back(app ? 0 : 1, !starts ? 2 : name.size() == words[0].size() ? 0 : 1, name.size(), static_cast<std::uint32_t>(i));
                continue;
            }
            const std::string low = lower(name);
            const bool app = low.ends_with(".lnk") || low.ends_with(".exe");
            mine.emplace_back(app ? 0 : 1, low == words[0] ? 0 : low.starts_with(words[0]) ? 1 : 2, low.size(), static_cast<std::uint32_t>(i));
        }
        counts[t] = mine.size();
        if (mine.size() > kCandidates) { // a single letter matches most of a drive: each worker hands on its best only
            std::nth_element(mine.begin(), mine.begin() + kCandidates - 1, mine.end());
            mine.resize(kCandidates);
        }
        found[t] = std::move(mine);
    };
    pool().run(threads, look); // the asking thread does its share
    std::vector<Candidate> hits;
    for (auto& part : found) {
        hits.insert(hits.end(), part.begin(), part.end());
    }
    for (const std::size_t count : counts) {
        out.total += count;
    }
    if (hits.size() > kCandidates) {
        std::nth_element(hits.begin(), hits.begin() + kCandidates - 1, hits.end());
        hits.resize(kCandidates);
    }
    for (const Candidate& hit : hits) {
        out.paths.push_back(path(std::get<3>(hit), drive));
    }
    sort_ranked(out.paths, words);
    if (out.paths.size() > kShown) {
        out.paths.resize(kShown);
    }
    return out;
}

Hits Index::files_under(std::string_view folder, std::span<const std::string> extensions, char drive, std::size_t max_bytes) const {
    Hits out;
    std::size_t bytes = 0;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].length == 0) {
            continue;
        }
        const std::string_view name = name_of(slots_[i]);
        const std::size_t dot = name.rfind('.');
        if (dot == std::string_view::npos) {
            continue;
        }
        const std::string_view extension = name.substr(dot + 1);
        const bool wanted = std::any_of(extensions.begin(), extensions.end(), [extension](const std::string& e) {
            return e.size() == extension.size() && std::equal(e.begin(), e.end(), extension.begin(), [](char a, char b) { return a == ascii_lower(b); });
        });
        if (!wanted) {
            continue; // most names end here, before any path is built
        }
        std::string full = path(static_cast<std::uint32_t>(i), drive);
        if (!lower(full).starts_with(folder)) {
            continue;
        }
        ++out.total;
        if (bytes + full.size() + 1 <= max_bytes) {
            bytes += full.size() + 1;
            out.paths.push_back(std::move(full));
        }
    }
    return out;
}

void Index::compact() {
    std::string names;
    names.reserve(names_.size() - std::min(garbage_, names_.size()));
    for (Slot& slot : slots_) {
        if (slot.length != 0) {
            const auto offset = static_cast<std::uint32_t>(names.size());
            names.append(name_of(slot));
            slot.offset = offset;
        }
    }
    names_ = std::move(names);
    garbage_ = 0;
}

void Index::shrink() {
    compact();
    slots_.shrink_to_fit();
    names_.shrink_to_fit();
}

std::vector<std::uint8_t> Index::snapshot(std::uint64_t journal_id, std::int64_t usn) const {
    std::vector<std::uint8_t> out;
    out.reserve(kHeader + slots_.size() * kSlotBytes + names_.size());
    out.insert(out.end(), std::begin(kMagic), std::end(kMagic));
    put_le(out, kSnapshotVersion);
    for (const std::uint64_t value : {journal_id, static_cast<std::uint64_t>(usn), std::uint64_t{slots_.size()}, std::uint64_t{names_.size()}, std::uint64_t{live_}}) {
        put_le(out, value);
    }
    for (const Slot& slot : slots_) {
        put_le(out, slot.parent);
        put_le(out, slot.offset);
        put_le(out, slot.length);
        put_le(out, std::uint16_t{0});
    }
    out.insert(out.end(), names_.begin(), names_.end());
    return out;
}

Result<Index::Loaded> Index::load(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < kHeader || std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0) {
        return Error{std::wstring(t(Text::idx_not_snapshot))};
    }
    if (const auto version = read_le<std::uint32_t>(bytes, 4); version != kSnapshotVersion) {
        return Error{tf<Text::idx_bad_version>(version, kSnapshotVersion)};
    }
    const auto number = [&bytes](std::size_t i) { return read_le<std::uint64_t>(bytes, 8 + i * 8); };
    const std::uint64_t slots = number(2), names = number(3), live = number(4);
    if (slots > kMaxRecords || names > UINT32_MAX || bytes.size() != kHeader + slots * kSlotBytes + names) {
        return Error{std::wstring(t(Text::idx_damaged))};
    }
    Loaded out;
    out.journal_id = number(0);
    out.usn = static_cast<std::int64_t>(number(1));
    Index& index = out.index;
    const std::size_t names_at = kHeader + static_cast<std::size_t>(slots) * kSlotBytes;
    index.names_.assign(reinterpret_cast<const char*>(bytes.data()) + names_at, static_cast<std::size_t>(names));
    index.slots_.resize(static_cast<std::size_t>(slots));
    std::size_t used = 0;
    for (std::size_t i = 0; i < index.slots_.size(); ++i) {
        const std::size_t at = kHeader + i * kSlotBytes;
        Slot& slot = index.slots_[i];
        slot = {read_le<std::uint32_t>(bytes, at), read_le<std::uint32_t>(bytes, at + 4), read_le<std::uint16_t>(bytes, at + 8), 0};
        if (slot.length == 0) {
            continue;
        }
        if (std::uint64_t{slot.offset} + slot.length > names || !valid_utf8(index.name_of(slot))) {
            return Error{std::wstring(t(Text::idx_damaged))};
        }
        slot.kind = kind_of(index.name_of(slot));
        ++index.live_;
        used += slot.length;
    }
    if (index.live_ != live) {
        return Error{std::wstring(t(Text::idx_damaged))};
    }
    index.garbage_ = static_cast<std::size_t>(names) - std::min<std::size_t>(used, static_cast<std::size_t>(names));
    return out;
}

std::string to_reply(const Hits& hits) {
    std::string out = std::to_string(hits.total) + '\n';
    for (const std::string& path : hits.paths) {
        if (std::none_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; })) {
            out += path;
            out += '\n';
        }
    }
    return out;
}

Result<Hits> from_reply(std::string_view text) {
    Hits out;
    const std::size_t first = text.find('\n');
    const std::string_view total = text.substr(0, first);
    if (first == std::string_view::npos || total.empty() || total.size() > 12 || !std::all_of(total.begin(), total.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return Error{std::wstring(t(Text::idx_bad_reply))};
    }
    for (const char c : total) {
        out.total = out.total * 10 + static_cast<std::size_t>(c - '0');
    }
    for (std::size_t at = first + 1; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        if (end > at) {
            out.paths.emplace_back(text.substr(at, end - at));
        }
        at = end + 1;
    }
    return out;
}

std::vector<std::string> split_words(std::string_view typed) {
    std::vector<std::string> out;
    const std::string low = lower(typed);
    std::size_t at = 0;
    while (at < low.size()) {
        const std::size_t end = std::min(low.find_first_of(" \t\r\n", at), low.size());
        if (end > at) {
            out.emplace_back(low.substr(at, end - at));
        }
        at = end + 1;
    }
    return out;
}

std::string lower(std::string_view utf8) {
    if (is_ascii(utf8)) {
        std::string out(utf8);
        std::transform(out.begin(), out.end(), out.begin(), ascii_lower);
        return out;
    }
    std::wstring wide = to_wide(utf8);
    CharLowerBuffW(wide.data(), static_cast<DWORD>(wide.size())); // Windows' own table, the one file names are compared with
    return to_utf8(wide);
}

bool contains_word(std::string_view name, std::string_view word) {
    if (word.empty()) {
        return true;
    }
    if (is_ascii(word)) {
        return holds(name, word) || ((kind_of(name) & kOdd) != 0 && lower(name).find(word) != std::string::npos);
    }
    return !is_ascii(name) && lower(name).find(word) != std::string::npos;
}

void sort_ranked(std::vector<std::string>& paths, std::span<const std::string> words) {
    const std::string_view first = words.empty() ? std::string_view() : std::string_view(words[0]);
    std::vector<std::pair<std::tuple<int, int, int, std::size_t>, std::string>> keyed;
    keyed.reserve(paths.size());
    for (std::string& path : paths) {
        auto key = rank(path, first);
        keyed.emplace_back(key, std::move(path));
    }
    std::sort(keyed.begin(), keyed.end());
    for (std::size_t i = 0; i < paths.size(); ++i) {
        paths[i] = std::move(keyed[i].second);
    }
}

} // namespace wincpp::index
