#include "events.h"

#include <mutex>
#include <thread>

#include <winrt/Windows.ApplicationModel.Appointments.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

namespace wincpp::panel::events {

namespace {

namespace ap = winrt::Windows::ApplicationModel::Appointments;

std::mutex g_lock;
Month g_month;
std::vector<Event> g_found;

constexpr int kBefore = 31; // days before the month that are read too: an event may have begun there and still run
constexpr unsigned kMost = 2000;

/// The moment a day begins where the user is, as Windows' calendar counts time.
bool day_start(Date day, winrt::Windows::Foundation::DateTime& out) {
    SYSTEMTIME local{}, utc{};
    local.wYear = static_cast<WORD>(day.year);
    local.wMonth = static_cast<WORD>(day.month);
    local.wDay = static_cast<WORD>(day.day);
    FILETIME time{};
    if (TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) == 0 || SystemTimeToFileTime(&utc, &time) == 0) {
        return false;
    }
    out = winrt::clock::from_file_time(time);
    return true;
}

std::vector<Event> read(Month month) {
    std::vector<Event> out;
    const Date first = add_days({month.year, month.month, 1}, -kBefore);
    winrt::Windows::Foundation::DateTime from{};
    if (days_in(month) == 0 || !day_start(first, from)) {
        return out;
    }
    const ap::AppointmentStore store = ap::AppointmentManager::RequestStoreAsync(ap::AppointmentStoreAccessType::AllCalendarsReadOnly).get();
    if (!store) {
        return out;
    }
    ap::FindAppointmentsOptions options;
    options.MaxCount(kMost);
    for (const winrt::hstring& name : {ap::AppointmentProperties::Subject(), ap::AppointmentProperties::Location(), ap::AppointmentProperties::StartTime(),
             ap::AppointmentProperties::Duration(), ap::AppointmentProperties::AllDay()}) {
        options.FetchProperties().Append(name);
    }
    const auto length = std::chrono::hours(24LL * (kBefore + days_in(month) + 1)); // a day more: the hour a clock change takes
    for (const ap::Appointment& a : store.FindAppointmentsAsync(from, length, options).get()) {
        const FILETIME time = winrt::clock::to_file_time(a.StartTime());
        SYSTEMTIME utc{}, local{};
        if (FileTimeToSystemTime(&time, &utc) == 0 || SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) == 0) {
            continue;
        }
        Event e;
        e.day = {local.wYear, local.wMonth, local.wDay};
        e.start_minute = local.wHour * 60 + local.wMinute;
        e.minutes = std::chrono::duration_cast<std::chrono::minutes>(a.Duration()).count();
        e.all_day = a.AllDay();
        e.subject = a.Subject().c_str();
        e.place = a.Location().c_str();
        out.push_back(std::move(e));
    }
    return out;
}

} // namespace

void ask(HWND window, UINT message, Month month) {
    std::thread([window, message, month] {
        std::vector<Event> found;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            found = read(month);
        } catch (...) {
            found.clear(); // no calendar on this Windows, or it may not be read: the month shows without events
        }
        {
            const std::lock_guard guard(g_lock);
            g_month = month;
            g_found = std::move(found);
        }
        PostMessageW(window, message, ticket(month), 0);
    }).detach();
}

std::vector<Event> take(Month month) {
    const std::lock_guard guard(g_lock);
    return g_month == month ? g_found : std::vector<Event>();
}

} // namespace wincpp::panel::events
