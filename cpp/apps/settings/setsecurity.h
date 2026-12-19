// The Security and Windows Update pages without Windows: Defender's threat history out of event XML, what the
// Security Center's answers mean, and which updates are picked.
#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::settings {

// ---- security ----

struct Threat {
    std::wstring name, date, action, path; // date as "2026-12-10"
    bool quarantined = false;
    bool operator==(const Threat&) const = default;
};
/// The newest detections out of Defender's events 1116 and 1117, newest event first as the log gives them. One
/// detection logs several events: the first seen (its latest) counts. At most eight.
std::vector<Threat> threats_from(std::span<const std::wstring> event_xml);

enum class Health { ok, attention, unknown };
/// From WscGetSecurityProviderHealth: its result and the health it wrote (0 is good).
Health health_of(long result, int health) noexcept;

/// SmartScreen: on unless Explorer's setting says "Off" or the policy says 0.
bool smartscreen_on(const std::optional<std::wstring>& setting, std::optional<std::uint32_t> policy) noexcept;

// ---- Windows Update ----

struct Update {
    std::wstring id, title; // the id is the same after another search
    bool optional = false;  // Windows would not install it by itself: drivers, previews
    bool driver = false;
    bool operator==(const Update&) const = default;
};
/// How many updates Windows would install by itself.
std::size_t available(std::span<const Update> found) noexcept;
/// Picks an optional update to install, or unpicks it.
void toggle_pick(std::vector<std::wstring>& picks, std::wstring_view id);
/// After a new search: a pick stays only while its update is still offered as optional.
void keep_picks(std::vector<std::wstring>& picks, std::span<const Update> found);
/// What one install run takes: with `picked` the optional ones that were picked, else all that are not optional.
bool wanted(const Update& update, bool picked, std::span<const std::wstring> picks) noexcept;

} // namespace wincpp::settings
