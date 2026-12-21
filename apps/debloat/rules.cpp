#include "rules.h"

#include <wincpp/utf16.h>

namespace wincpp::debloat {

namespace {

constexpr ServiceItem kServices[] = {
    {L"DiagTrack", Text::d_svc_diagtrack},
    {L"dmwappushservice", Text::d_svc_wappush},
    {L"MapsBroker", Text::d_svc_maps},
    {L"RetailDemo", Text::d_svc_retail},
    {L"WerSvc", Text::d_svc_wer},
    {L"Fax", Text::d_svc_fax},
    {L"DPS", Text::d_svc_dps},
    {L"WdiServiceHost", Text::d_svc_wdi_service},
    {L"WdiSystemHost", Text::d_svc_wdi_system},
    {L"whesvc", Text::d_svc_whesvc},
    {L"TrkWks", Text::d_svc_trkwks},
    {L"WSAIFabricSvc", Text::d_svc_aifabric},
    // PcaSvc stays on (older games need it)
};

/// Updater services of non-browser apps; winget updates the apps instead.
constexpr ServiceItem kUpdaterServices[] = {
    {L"AdobeARMservice", Text::d_upd_acrobat},
    {L"AdobeUpdateService", Text::d_upd_adobe},
    {L"AGSService", Text::d_upd_adobe_genuine},
    {L"AGMService", Text::d_upd_adobe_monitor},
    {L"MozillaMaintenance", Text::d_upd_mozilla},
    {L"dbupdate", Text::d_upd_dropbox},
    {L"dbupdatem", Text::d_upd_dropbox},
    {L"ccleaner", Text::d_upd_ccleaner},
    {L"ccleanerm", Text::d_upd_ccleaner},
};

/// Windows' own index of file names and contents. WinCpp's search has its own; what still asks Windows' is search
/// inside Outlook and search by a file's contents.
constexpr ServiceItem kSearchServices[] = {
    {L"WSearch", Text::d_svc_wsearch},
};

#define WINCPP_POLICY(sub) LR"(HKLM\SOFTWARE\Policies\Microsoft\Windows\)" sub
#define WINCPP_CDM LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\ContentDeliveryManager)"

constexpr RegItem kRegistry[] = {
    {WINCPP_POLICY(L"DataCollection"), L"AllowTelemetry", 0, Text::d_reg_telemetry},
    {WINCPP_POLICY(L"DataCollection"), L"DoNotShowFeedbackNotifications", 1, Text::d_reg_feedback},
    {WINCPP_POLICY(L"WindowsCopilot"), L"TurnOffWindowsCopilot", 1, Text::d_reg_copilot},
    {WINCPP_POLICY(L"WindowsAI"), L"DisableAIDataAnalysis", 1, Text::d_reg_recall},
    {WINCPP_POLICY(L"CloudContent"), L"DisableWindowsConsumerFeatures", 1, Text::d_reg_consumer},
    {WINCPP_POLICY(L"CloudContent"), L"DisableCloudOptimizedContent", 1, Text::d_reg_cloud},
    {WINCPP_POLICY(L"CloudContent"), L"DisableSoftLanding", 1, Text::d_reg_tips},
    {WINCPP_POLICY(L"AdvertisingInfo"), L"DisabledByGroupPolicy", 1, Text::d_reg_ad_id},
    {WINCPP_POLICY(L"System"), L"EnableActivityFeed", 0, Text::d_reg_activity},
    {WINCPP_POLICY(L"System"), L"PublishUserActivities", 0, Text::d_reg_activity_local},
    {WINCPP_POLICY(L"GameDVR"), L"AllowGameDVR", 0, Text::d_reg_gamedvr},
    {LR"(HKLM\SOFTWARE\Policies\Microsoft\Edge)", L"StartupBoostEnabled", 0, Text::d_reg_edge_boost},
    {LR"(HKLM\SOFTWARE\Policies\Microsoft\Edge)", L"BackgroundModeEnabled", 0, Text::d_reg_edge_background},
    {LR"(HKCU\Software\Policies\Microsoft\Windows\Explorer)", L"DisableSearchBoxSuggestions", 1, Text::d_reg_web_search},
    {WINCPP_CDM, L"SilentInstalledAppsEnabled", 0, Text::d_reg_silent_apps},
    {WINCPP_CDM, L"PreInstalledAppsEnabled", 0, Text::d_reg_preinstalled},
    {WINCPP_CDM, L"OemPreInstalledAppsEnabled", 0, Text::d_reg_oem},
    {WINCPP_CDM, L"SystemPaneSuggestionsEnabled", 0, Text::d_reg_start_ads},
    {WINCPP_CDM, L"SubscribedContent-338388Value", 0, Text::d_reg_start_suggest},
    {WINCPP_CDM, L"SubscribedContent-338389Value", 0, Text::d_reg_tips_suggest},
    {WINCPP_CDM, L"SubscribedContent-353694Value", 0, Text::d_reg_settings_suggest},
    {WINCPP_CDM, L"SubscribedContent-353696Value", 0, Text::d_reg_settings_suggest},
    {WINCPP_CDM, L"RotatingLockScreenOverlayEnabled", 0, Text::d_reg_lock_ads},
};

constexpr RegItem kNtfs[] = {
    {LR"(HKLM\SYSTEM\CurrentControlSet\Control\FileSystem)", L"NtfsDisableLastAccessUpdate", 0x8000'0001, Text::d_reg_last_access},
    {LR"(HKLM\SYSTEM\CurrentControlSet\Control\FileSystem)", L"NtfsDisable8dot3NameCreation", 1, Text::d_reg_short_names},
};

constexpr RegItem kBackground[] = {
    {WINCPP_POLICY(L"AppPrivacy"), L"LetAppsRunInBackground", 2, Text::d_reg_background_apps},
    {WINCPP_POLICY(L"DeliveryOptimization"), L"DODownloadMode", 0, Text::d_reg_p2p_updates},
    {LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize)", L"StartupDelayInMSec", 0, Text::d_reg_startup_delay},
};

constexpr RegItem kVbs[] = {
    {LR"(HKLM\SYSTEM\CurrentControlSet\Control\DeviceGuard)", L"EnableVirtualizationBasedSecurity", 0, Text::d_reg_vbs},
    {LR"(HKLM\SYSTEM\CurrentControlSet\Control\DeviceGuard\Scenarios\HypervisorEnforcedCodeIntegrity)", L"Enabled", 0, Text::d_reg_hvci},
};

#undef WINCPP_POLICY
#undef WINCPP_CDM

/// Scheduled tasks whose path starts with one of these (case ignored).
constexpr std::wstring_view kUpdaterTasks[] = {
    LR"(\Adobe Acrobat Update Task)", LR"(\AdobeGCInvoker)", LR"(\Mozilla\Firefox Background Update)", LR"(\Mozilla\Firefox Default Browser Agent)",
    LR"(\DropboxUpdateTaskMachine)", LR"(\CCleaner Update)", LR"(\CCleanerSkipUAC)", LR"(\Opera scheduled Autoupdate)",
    LR"(\Opera GX scheduled Autoupdate)", LR"(\Opera scheduled assistant Autoupdate)", LR"(\AppleSoftwareUpdate)",
    LR"(\OneDrive Standalone Update Task)", LR"(\OneDrive Reporting Task)", LR"(\ZoomUpdateTask)",
};

constexpr std::wstring_view kDefenderProcesses[] = {L"cargo.exe", L"rustc.exe"};

/// Ad and tracker hosts. No Microsoft domains: Defender reports hosts entries for them as SettingsModifier:Win32/HostsFileHijack.
constexpr std::string_view kBlocked[] = {
    "doubleclick.net", "ad.doubleclick.net", "static.doubleclick.net", "stats.g.doubleclick.net", "googleads.g.doubleclick.net",
    "pubads.g.doubleclick.net", "securepubads.g.doubleclick.net", "cm.g.doubleclick.net", "googleadservices.com", "www.googleadservices.com",
    "pagead2.googlesyndication.com", "tpc.googlesyndication.com", "adservice.google.com", "partner.googleadservices.com",
    "google-analytics.com", "www.google-analytics.com", "ssl.google-analytics.com", "analytics.google.com", "googletagservices.com",
    "www.googletagservices.com", "app-measurement.com", "adnxs.com", "ib.adnxs.com", "secure.adnxs.com", "acdn.adnxs.com",
    "ads.yahoo.com", "analytics.yahoo.com", "advertising.com", "ads.pubmatic.com", "image6.pubmatic.com", "simage2.pubmatic.com",
    "ads.rubiconproject.com", "fastlane.rubiconproject.com", "pixel.rubiconproject.com", "openx.net", "us-ads.openx.net",
    "rtb.openx.net", "criteo.com", "static.criteo.net", "bidder.criteo.com", "dis.criteo.com", "taboola.com", "cdn.taboola.com",
    "trc.taboola.com", "outbrain.com", "widgets.outbrain.com", "log.outbrain.com", "amazon-adsystem.com", "aax.amazon-adsystem.com",
    "c.amazon-adsystem.com", "s.amazon-adsystem.com", "adsrvr.org", "match.adsrvr.org", "insight.adsrvr.org", "casalemedia.com",
    "as.casalemedia.com", "smartadserver.com", "www.smartadserver.com", "moatads.com", "z.moatads.com", "px.moatads.com",
    "scorecardresearch.com", "sb.scorecardresearch.com", "b.scorecardresearch.com", "quantserve.com", "pixel.quantserve.com",
    "quantcount.com", "hotjar.com", "static.hotjar.com", "script.hotjar.com", "vars.hotjar.com", "mouseflow.com", "cdn.mouseflow.com",
    "crazyegg.com", "script.crazyegg.com", "mixpanel.com", "api.mixpanel.com", "cdn.mxpnl.com", "segment.io", "api.segment.io",
    "cdn.segment.com", "amplitude.com", "api.amplitude.com", "api2.amplitude.com", "branch.io", "api2.branch.io", "app.adjust.com",
    "adjust.com", "appsflyer.com", "t.appsflyer.com", "inapps.appsflyer.com", "adcolony.com", "ads30.adcolony.com", "unityads.unity3d.com",
    "auction.unityads.unity3d.com", "applovin.com", "ms.applovin.com", "rt.applovin.com", "mopub.com", "ads.mopub.com", "inmobi.com",
    "chartboost.com", "live.chartboost.com", "vungle.com", "api.vungle.com", "yieldmo.com", "sharethrough.com", "btlr.sharethrough.com",
    "33across.com", "ssc.33across.com", "media.net", "contextual.media.net", "zedo.com", "revcontent.com", "trends.revcontent.com",
    "mgid.com", "servicer.mgid.com", "propellerads.com", "popads.net", "popcash.net", "exoclick.com", "syndication.exoclick.com",
    "adform.net", "track.adform.net", "serving-sys.com", "bs.serving-sys.com", "flashtalking.com", "servedby.flashtalking.com",
    "bluekai.com", "tags.bluekai.com", "krxd.net", "cdn.krxd.net", "demdex.net", "dpm.demdex.net", "everesttech.net",
    "omtrdc.net", "2o7.net", "tapad.com", "addthis.com", "s7.addthis.com", "sharethis.com", "w.sharethis.com", "ads.tiktok.com",
    "analytics.tiktok.com", "ads-api.tiktok.com", "an.facebook.com", "pixel.facebook.com", "ads.linkedin.com", "px.ads.linkedin.com",
    "ads.twitter.com", "static.ads-twitter.com", "ads-api.twitter.com", "analytics.twitter.com", "ads.reddit.com", "events.reddit.com",
    "ads.pinterest.com", "ct.pinterest.com", "an.yandex.ru", "mc.yandex.ru", "adfox.yandex.ru", "ads.adfox.ru", "top-fwz1.mail.ru",
    "ad.mail.ru", "rs.mail.ru", "counter.yadro.ru", "ssp.rambler.ru", "kraken.rambler.ru",
};

constexpr std::wstring_view kGroupNames[] = {L"base", L"updaters", L"defender", L"ntfs", L"dns", L"background", L"vbs", L"search"};

/// Task paths are ASCII in the list: lower case without a Windows call keeps this file pure.
std::wstring lower(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

} // namespace

std::optional<Group> parse_group(std::wstring_view name) noexcept {
    for (std::size_t i = 1; i < std::size(kGroupNames); ++i) { // 0 is the base group: it has no name to type
        if (kGroupNames[i] == name) {
            return static_cast<Group>(i);
        }
    }
    return std::nullopt;
}

std::wstring journal_name(Group group) {
    return std::wstring(kJournalPrefix) + std::wstring(kGroupNames[static_cast<std::size_t>(group)]) + L".journal";
}

std::span<const ServiceItem> services(Group group) noexcept {
    switch (group) {
    case Group::base: return kServices;
    case Group::updaters: return kUpdaterServices;
    case Group::search: return kSearchServices;
    default: return {};
    }
}

std::span<const RegItem> registry(Group group) noexcept {
    switch (group) {
    case Group::base: return kRegistry;
    case Group::ntfs: return kNtfs;
    case Group::background: return kBackground;
    case Group::vbs: return kVbs;
    default: return {};
    }
}

bool is_updater_task(std::wstring_view task_path) {
    const std::wstring path = lower(task_path);
    for (const std::wstring_view prefix : kUpdaterTasks) {
        if (path.starts_with(lower(prefix))) {
            return true;
        }
    }
    return false;
}

std::span<const std::wstring_view> defender_processes() noexcept {
    return kDefenderProcesses;
}

std::vector<std::wstring> parse_vdf_paths(std::string_view vdf) {
    std::vector<std::wstring> out;
    while (!vdf.empty()) {
        const std::size_t nl = vdf.find('\n');
        const std::string_view line = vdf.substr(0, nl);
        vdf.remove_prefix(nl == std::string_view::npos ? vdf.size() : nl + 1);
        // "path"<tabs>"D:\\SteamLibrary": the text between the first and the third pair of quotes
        const std::size_t q1 = line.find('"'), q2 = q1 == std::string_view::npos ? q1 : line.find('"', q1 + 1);
        const std::size_t q3 = q2 == std::string_view::npos ? q2 : line.find('"', q2 + 1), q4 = q3 == std::string_view::npos ? q3 : line.find('"', q3 + 1);
        if (q4 == std::string_view::npos || line.substr(q1 + 1, q2 - q1 - 1) != "path") {
            continue;
        }
        std::string path;
        const std::string_view raw = line.substr(q3 + 1, q4 - q3 - 1);
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') {
                ++i;
            }
            path += raw[i];
        }
        out.push_back(to_wide(path));
    }
    return out;
}

std::string hosts_body() {
    std::string out;
    for (const std::string_view domain : kBlocked) {
        out += "0.0.0.0 ";
        out += domain;
        out += "\r\n";
    }
    return out;
}

std::size_t hosts_count() noexcept {
    return std::size(kBlocked);
}

} // namespace wincpp::debloat
