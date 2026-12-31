// SPDX-License-Identifier: GPL-3.0-only
#include "system.h"

#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <netlistmgr.h>

#include <unknwn.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

#include "bloom_language.h"
#include "launcher.h"
#include "shell_signs.h"
#include "volume_wheel.h"

namespace own::system_signs {

namespace {

namespace wun = winrt::Windows::UI::Notifications;
namespace wnc = winrt::Windows::Networking::Connectivity;
using shell_signs::Role;
using winrt::com_ptr;

constexpr int kKinds = int(Kind::kBell) + 1;
constexpr uint32_t Bit(Kind kind) {
    return 1u << int(kind);
}
constexpr uint32_t kAll = (1u << kKinds) - 1;
constexpr uint32_t kOtherSpeakers = 1u << kKinds;  // besides the volume: it is another device's from now on
constexpr uint32_t kActivation = 1u << (kKinds + 1);
constexpr uint32_t kInput = Bit(Kind::kLanguage) | Bit(Kind::kMode);
constexpr uint32_t kQuickChanged = 1u << (kKinds + 2), kClockChanged = 1u << (kKinds + 3);

constexpr uint32_t kShellContent = kAll & ~(Bit(Kind::kVolume) | Bit(Kind::kBattery));

constexpr DWORD kApartMs = 100;  // between two readings, while a slider moves
constexpr DWORD kLeaveMs = 1000;

using Words = bloom::Phrase;
constexpr Words kMicrophone{L"마이크", L"Microphone", L"マイク", L"麦克风"};
constexpr Words kLocation{L"위치", L"Location", L"位置", L"位置"};
constexpr Words kNetwork{L"네트워크", L"Network", L"ネットワーク", L"网络"};
constexpr Words kConnected{L"연결됨", L"Connected", L"接続済み", L"已连接"};
constexpr Words kNotConnected{L"연결 안 됨", L"Not connected", L"未接続", L"未连接"};
constexpr Words kVolume{L"볼륨", L"Volume", L"音量", L"音量"};
constexpr Words kMuted{L"음소거", L"Muted", L"ミュート中", L"已静音"};
constexpr Words kNoOutput{L"출력 장치 없음", L"No output device", L"出力デバイスがありません", L"无输出设备"};
constexpr Words kBattery{L"배터리", L"Battery", L"バッテリー", L"电池"};
constexpr Words kBell{L"알림 벨", L"Notification bell", L"通知ベル", L"通知铃铛"};
constexpr Words kQuiet{L"방해 금지", L"Do Not Disturb", L"応答不可", L"勿扰模式"};

constexpr Words kAirplane{L"비행기 모드", L"Airplane mode", L"機内モード", L"飞行模式"};
constexpr Words kWired{L"유선 연결", L"Wired", L"有線接続", L"有线连接"};
constexpr Words kMobileData{L"셀룰러", L"Mobile data", L"モバイルデータ", L"移动数据"};
constexpr Words kOnPower{L"전원 연결됨", L"Plugged in", L"電源接続中", L"已接通电源"};
constexpr Words kSavingBattery{L"절전 모드", L"Battery saver", L"省電力モード", L"节电模式"};
constexpr Words kCharging{L"충전 중", L"Charging", L"充電中", L"正在充电"};
constexpr Words kNoInternet{L"인터넷 없음", L"No internet", L"インターネットなし", L"无互联网连接"};
constexpr Words kInUse{L"사용 중", L"In use", L"使用中", L"正在使用"};
constexpr Words kInputMode{L"입력 모드", L"Input mode", L"入力モード", L"输入模式"};
constexpr Words kMicLocation{L"마이크와 위치 사용 중", L"Mic and location in use", L"マイクと位置情報を使用中",
                             L"正在使用麦克风和位置"};
constexpr Words kNewAlerts{L"새 알림 있음", L"New notifications", L"新しい通知があります", L"有新通知"};
constexpr Words kNoAlerts{L"새 알림 없음", L"No new notifications", L"新しい通知はありません", L"没有新通知"};

std::wstring Name(const Words& what, const std::wstring& state = {}) {
    return state.empty() ? Say(what) : std::wstring(Say(what)) + L", " + state;
}

std::wstring Percent(int value) {
    return std::to_wstring(value) + L" %";
}

// Shared with what Windows calls on threads of its own: whoever is last lets go of it.
struct Shared {
    HWND host = nullptr;
    uint32_t wanted = 0;  // the kinds that are shown
    bool native = false, whenNew = false;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE first = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // the first reading is there
    std::atomic<bool> stop = false;
    std::atomic<uint32_t> news = 0;
    std::mutex gate;
    WheelSteps volume;
    com_ptr<IAudioEndpointVolume> speakers;
    std::atomic<uint64_t> changed = 0;
    uint64_t connected = 0;
    bool turning = false;
    std::optional<std::vector<Sign>> latest;

    Shared() = default;
    Shared(const Shared&) = delete;
    ~Shared() {
        CloseHandle(wake);
        CloseHandle(first);
    }
    void Tell(uint32_t what) {
        if (what & kOtherSpeakers) ++changed;
        if (what & kInput) what |= kInput;
        if (!(what & (wanted | kOtherSpeakers | kQuickChanged | kClockChanged)) &&
            !(what == kActivation && (wanted & kInput)))
            return;
        news |= what;
        SetEvent(wake);
    }
};
std::shared_ptr<Shared> g_shared;
HANDLE g_thread = nullptr;
HPOWERNOTIFY g_power[3]{};
// GUID_POWER_SAVING_STATUS is missing from older MinGW headers.
constexpr GUID kPowerSaving{0xe00958c0, 0xc213, 0x4ace, {0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5}};

// Only leaves word: Windows must not be kept waiting in it, nor be asked anything.
struct Sink : winrt::implements<Sink,
                                IAudioEndpointVolumeCallback,
                                IMMNotificationClient,
                                INetworkListManagerEvents,
                                IUIAutomationPropertyChangedEventHandler,
                                IUIAutomationStructureChangedEventHandler> {
    explicit Sink(std::shared_ptr<Shared> to) : shared(std::move(to)) {}

    STDMETHODIMP OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override { return News(Bit(Kind::kVolume)); }
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        return flow == eRender && role == eMultimedia ? News(Bit(Kind::kVolume) | kOtherSpeakers) : S_OK;
    }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
    STDMETHODIMP ConnectivityChanged(NLM_CONNECTIVITY) override { return News(Bit(Kind::kNetwork)); }

    STDMETHODIMP HandlePropertyChangedEvent(IUIAutomationElement*, PROPERTYID, VARIANT) override {
        return News(kShellContent);
    }
    STDMETHODIMP HandleStructureChangedEvent(IUIAutomationElement*, StructureChangeType, SAFEARRAY*) override {
        return News(kShellContent);
    }

    HRESULT News(uint32_t what) {
        shared->Tell(what);
        return S_OK;
    }
    std::shared_ptr<Shared> shared;
};

// The shared buttons also report unrelated changes (clock ticks, volume steps). Update their own
// contents without scanning the tray or touching the privacy keys on each such event.
struct ButtonChanged : winrt::implements<ButtonChanged, IUIAutomationPropertyChangedEventHandler> {
    ButtonChanged(std::shared_ptr<Shared> to, uint32_t bits) : shared(std::move(to)), news(bits) {}
    STDMETHODIMP HandlePropertyChangedEvent(IUIAutomationElement*, PROPERTYID, VARIANT) override {
        shared->Tell(news);
        return S_OK;
    }
    std::shared_ptr<Shared> shared;
    uint32_t news;
};

// The accessibility objects never leave this worker. A provider may finish delivering a callback
// after we unsubscribe: the callback owns just the wake-up state, not the reader or the pill.
class NativeButtons {
public:
    explicit NativeButtons(winrt::com_ptr<Sink> sink) : sink_(std::move(sink)) {}
    ~NativeButtons() { Detach(); }

    void Update() {
        const auto until = GetTickCount64() + kBudgetMs;
        const DWORD explorer = shell_signs::Owner(GetShellWindow());
        const auto bar = shell_signs::Primary(explorer);
        if (bar != bar_ || pid_ != explorer) {
            Detach();
            bar_ = bar;
            pid_ = explorer;
            row_ = {};
            query_ = {};
            misses_ = 0;
        }
        if (!bar) return;
        if (!uia_) {
            if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(uia_.put()))))
                return;
            uia_->put_ConnectionTimeout(350);
            uia_->put_TransactionTimeout(350);
        }
        if (!query_.buttons) {
            shell_signs::Query query;
            if (!query.Prepare(uia_.get(), explorer)) return;
            query_ = std::move(query);
        }
        auto next = shell_signs::Read(uia_.get(), bar, explorer, until, &query_);
        if (!next.root) {
            // A failed snapshot does not prove the bell is empty. Do not keep a removed icon indefinitely.
            if (++misses_ >= 2) {
                Detach();
                row_ = {};
                query_ = {};
            }
            return;
        }
        misses_ = 0;
        if (!Same(row_.root.Get(), next.root.Get())) Detach();
        if (!watching_)
            watching_ = SUCCEEDED(
                uia_->AddStructureChangedEventHandler(next.root.Get(), TreeScope_Subtree, nullptr, sink_.get()));
        Observe(next, until);
        row_ = std::move(next);
    }

    // Refetch descendants of known buttons only. A structure change rebuilds the row.
    void Refresh(uint32_t bits) {
        if (!row_.root) return;
        if (shell_signs::Owner(bar_) != pid_ || shell_signs::Owner(GetShellWindow()) != pid_) {
            Detach();
            row_ = {};
            return;
        }
        const auto until = GetTickCount64() + kBudgetMs;
        for (auto& b : row_.buttons) {
            const Role role = b.icon.role;
            if (!((bits & kInput && (role == Role::kMode || role == Role::kLanguage)) ||
                  (bits & kQuickChanged && b.icon.detail == shell_signs::Detail::kNetwork) ||
                  (bits & kClockChanged && role == Role::kClock)))
                continue;
            if (GetTickCount64() >= until) break;
            bool failed = false;
            const auto fresh = query_.Read(b.target.Get(), pid_, nullptr, &failed);
            if (failed || GetTickCount64() >= until) break;
            if (fresh.role != role) {
                // Reuse as a different control changes which events are needed.
                b.icon = {};
                sink_->shared->Tell(kShellContent);
            } else {
                if (fresh.detail != b.icon.detail) sink_->shared->Tell(kShellContent);
                b.icon = fresh;
            }
        }
    }

    bool Has(Role role) const { return row_.Find(role) != nullptr; }
    wchar_t Glyph(Role role) const { return row_.Glyph(role); }

private:
    static constexpr ULONGLONG kBudgetMs = 400;
    using Handler = IUIAutomationPropertyChangedEventHandler;
    struct Watch {
        shell_signs::Element node;
        Handler* handler;  // owned by this reader until Detach
    };

    Handler* HandlerFor(Role role) {
        const auto wanted = sink_->shared->wanted;
        switch (role) {
            case Role::kClock:
                if (!(wanted & Bit(Kind::kBell))) return nullptr;
                if (!clock_) clock_ = winrt::make_self<ButtonChanged>(sink_->shared, kClockChanged);
                return clock_.get();
            case Role::kQuick:
                if (!(wanted & Bit(Kind::kNetwork))) return nullptr;
                if (!quick_) quick_ = winrt::make_self<ButtonChanged>(sink_->shared, kQuickChanged);
                return quick_.get();
            case Role::kLanguage:
            case Role::kMode:
                return wanted & kInput ? sink_.get() : nullptr;
            case Role::kCopilot:
                return nullptr;  // presence only
            case Role::kUnknown:
                return wanted & (kShellContent & ~Bit(Kind::kCopilot)) ? sink_.get() : nullptr;
            default:
                // The same main-stack control can change between microphone, location, Studio and Recall.
                return wanted &
                               (Bit(Kind::kMicrophone) | Bit(Kind::kLocation) | Bit(Kind::kStudio) | Bit(Kind::kRecall))
                           ? sink_.get()
                           : nullptr;
        }
    }

    void Observe(const shell_signs::Row& next, ULONGLONG until) {
        std::vector<Watch> watching;
        auto keep = [&](const shell_signs::Element& target, Role role) {
            auto handler = HandlerFor(role);
            if (!handler || GetTickCount64() >= until) return;
            auto it = std::find_if(observed_.begin(), observed_.end(), [&](const auto& w) {
                return w.handler == handler && Same(w.node.Get(), target.Get());
            });
            if (it != observed_.end()) {
                watching.push_back(std::move(*it));
                return;
            }
            PROPERTYID id = UIA_NamePropertyId;
            if (SUCCEEDED(uia_->AddPropertyChangedEventHandlerNativeArray(target.Get(), TreeScope_Subtree, nullptr,
                                                                          handler, &id, 1)))
                watching.push_back({target, handler});
        };
        const auto bell = next.FindPart(shell_signs::Detail::kBell);
        for (const auto& b : next.buttons) {
            if (b.icon.role == Role::kQuick && b.icon.detail != shell_signs::Detail::kNetwork) continue;
            if (b.icon.role == Role::kClock && bell && b.icon.detail != shell_signs::Detail::kBell) continue;
            keep(b.target, b.icon.role);
        }
        for (const auto& target : next.pending) keep(target, Role::kUnknown);
        for (const auto& w : observed_)
            if (w.node) uia_->RemovePropertyChangedEventHandler(w.node.Get(), w.handler);
        observed_ = std::move(watching);
    }

    bool Same(IUIAutomationElement* a, IUIAutomationElement* b) const {
        BOOL same = FALSE;
        return a && b && SUCCEEDED(uia_->CompareElements(a, b, &same)) && same;
    }
    void Detach() {
        for (const auto& w : observed_) uia_->RemovePropertyChangedEventHandler(w.node.Get(), w.handler);
        observed_.clear();
        if (watching_) uia_->RemoveStructureChangedEventHandler(row_.root.Get(), sink_.get());
        watching_ = false;
    }
    winrt::com_ptr<Sink> sink_;
    winrt::com_ptr<ButtonChanged> quick_, clock_;
    com_ptr<IUIAutomation2> uia_;
    shell_signs::Query query_;
    shell_signs::Row row_;
    std::vector<Watch> observed_;
    HWND bar_ = nullptr;
    DWORD pid_ = 0;
    unsigned misses_ = 0;
    bool watching_ = false;
};

// The programs that use the microphone or the location, as Windows keeps them for its privacy page (undocumented;
// bloom::call reads the same place for Discord). Each has the times it last began and ended, the end 0 while it goes
// on.
constexpr wchar_t kPrograms[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\";
constexpr wchar_t kUnpackaged[] = L"NonPackaged";  // the key that has those without a package below it

// When this Windows started, a FILETIME. The clock may have been set right since, which is a matter of seconds.
uint64_t Started() {
    constexpr uint64_t kMs = 10'000, kClockSlack = 60'000 * kMs;
    FILETIME t;
    GetSystemTimeAsFileTime(&t);
    return (uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) - GetTickCount64() * kMs - kClockSlack;
}

// A PC that lost its power leaves a use without an end behind, so one that began before `since` does not count.
bool InUse(HKEY programs, uint64_t since) {
    wchar_t name[256];  // no key's name is longer
    for (DWORD i = 0;; i++) {
        DWORD length = ARRAYSIZE(name);
        if (RegEnumKeyExW(programs, i, name, &length, nullptr, nullptr, nullptr, nullptr)) return false;
        if (!_wcsicmp(name, kUnpackaged)) {
            HKEY unpackaged = nullptr;
            if (RegOpenKeyExW(programs, name, 0, KEY_READ, &unpackaged)) continue;
            const bool used = InUse(unpackaged, since);
            RegCloseKey(unpackaged);
            if (used) return true;
            continue;
        }
        auto time = [&](const wchar_t* value, uint64_t& into) {
            DWORD size = sizeof(into);
            return !RegGetValueW(programs, name, value, RRF_RT_REG_QWORD, nullptr, &into, &size);
        };
        uint64_t began = 0, ended = 0;
        if (time(L"LastUsedTimeStart", began) && time(L"LastUsedTimeStop", ended) && !ended && began >= since)
            return true;
    }
}

class Uses {
public:
    explicit Uses(const wchar_t* what) : path_(std::wstring(kPrograms) + what) {}
    Uses(const Uses&) = delete;
    ~Uses() {
        if (key_) RegCloseKey(key_);
        CloseHandle(changed_);
    }

    bool Now() {
        if (!key_ && RegOpenKeyExW(HKEY_CURRENT_USER, path_.c_str(), 0, KEY_READ, &key_)) key_ = nullptr;
        // Before it is read: what comes meanwhile is told again.
        if (key_ && !listening_)
            listening_ = !RegNotifyChangeKeyValue(key_, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET,
                                                  changed_, TRUE);
        return key_ && InUse(key_, Started());
    }
    HANDLE Changed() const { return changed_; }
    void Told() { listening_ = false; }  // Windows tells of one change and has to be asked for the next

private:
    std::wstring path_;
    HKEY key_ = nullptr;
    HANDLE changed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bool listening_ = false;
};

// Holds on to what it reads from, so that another reading is cheap. For one thread.
class Reader {
public:
    explicit Reader(std::shared_ptr<Shared> shared)
        : shared_(std::move(shared)), sink_(winrt::make_self<Sink>(shared_)) {}
    Reader(const Reader&) = delete;
    ~Reader() {
        LeaveSpeakers();
        if (devices_) devices_->UnregisterEndpointNotificationCallback(sink_.get());
        LeaveNetworks();
    }

    // All the signs there are now, those in `news` read again.
    std::vector<Sign> Read(uint32_t news) {
        if (news & kOtherSpeakers) LeaveSpeakers();
        // A window activation alone need not walk the shell tree. A language notification can change
        // the IME even without a new keyboard layout, including when only the extra icon is visible.
        if ((news & (kInput | kActivation)) && (shared_->wanted & kInput)) {
            const auto layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), nullptr));
            if (layout != layout_ || (news & kInput)) news |= kInput;
            layout_ = layout;
        }
        if (shared_->native && (news & (kShellContent & ~kInput))) {
            badges_.Update();
            news |= kShellContent;
        } else if (shared_->native && (news & (kInput | kQuickChanged | kClockChanged))) {
            const auto network = badges_.Glyph(Role::kQuick), bell = badges_.Glyph(Role::kClock);
            badges_.Refresh(news);
            if (network != badges_.Glyph(Role::kQuick)) news |= Bit(Kind::kNetwork);
            if (bell != badges_.Glyph(Role::kClock)) news |= Bit(Kind::kBell);
        }
        if (news & (Bit(Kind::kMicrophone) | Bit(Kind::kLocation))) {
            const bool mic = (shared_->wanted & Bit(Kind::kMicrophone)) && microphone_.Now();
            const bool location = (shared_->wanted & Bit(Kind::kLocation)) && location_.Now();
            // Two actual buttons have two different targets. Combine registry evidence only when
            // Explorer offers neither one, or when the shell itself has one combined button.
            const bool micButton = badges_.Has(Role::kMic), locationButton = badges_.Has(Role::kLocation);
            combined_ = badges_.Has(Role::kBoth) || (mic && location && !micButton && !locationButton);
            mic_ = combined_ || mic || micButton;
            locationOn_ = combined_ || location || locationButton;
            news |= Bit(Kind::kMicrophone) | Bit(Kind::kLocation);
        }
        std::vector<Sign> all;
        for (int i = 0; i < kKinds; i++) {
            if (news & shared_->wanted & 1u << i) signs_[i] = One(Kind(i));
            if (signs_[i]) all.push_back(*signs_[i]);
        }
        return all;
    }

    // Sleeps until it is woken, and says what for. That may be nothing: the news was taken before its wake came.
    uint32_t Wait() {
        const HANDLE all[] = {shared_->wake, microphone_.Changed(), location_.Changed()};
        switch (WaitForMultipleObjects(ARRAYSIZE(all), all, FALSE, INFINITE)) {
            case WAIT_OBJECT_0:
                return shared_->news.exchange(0);
            case WAIT_OBJECT_0 + 1:
                microphone_.Told();
                return Bit(Kind::kMicrophone);
            case WAIT_OBJECT_0 + 2:
                location_.Told();
                return Bit(Kind::kLocation);
        }
        shared_->stop = true;  // an event could not be made
        return 0;
    }

private:
    std::optional<Sign> One(Kind kind) {
        switch (kind) {
            case Kind::kMicrophone:
                if (combined_) return Sign{kind, L"\xF47F", {}, Say(kMicLocation)};
                if (mic_) return Sign{kind, L"\xE720", {}, Name(kMicrophone, Say(kInUse))};
                return std::nullopt;
            case Kind::kLocation:
                if (combined_) {
                    if (shared_->wanted & Bit(Kind::kMicrophone)) return std::nullopt;
                    return Sign{kind, L"\xF47F", {}, Say(kMicLocation)};
                }
                if (locationOn_) return Sign{kind, L"\xE81D", {}, Name(kLocation, Say(kInUse))};
                return std::nullopt;
            case Kind::kStudio:
                if (badges_.Has(Role::kStudio)) return Sign{kind, L"\xEABC", {}, L"Windows Studio Effects"};
                return std::nullopt;
            case Kind::kRecall:
                // The shell uses a private font for Recall. Use the public history glyph, not an unrelated code point.
                if (badges_.Has(Role::kRecall)) return Sign{kind, L"\xE81C", {}, L"Recall"};
                return std::nullopt;
            case Kind::kCopilot:
                if (badges_.Has(Role::kCopilot)) return Sign{kind, L"\xE8BD", {}, L"Copilot"};
                return std::nullopt;
            case Kind::kMode:
                if (auto glyph = badges_.Glyph(Role::kMode)) {
                    if ((glyph == L'가' || glyph == 0xE980) && PRIMARYLANGID(LOWORD(ULONG_PTR(layout_))) != LANG_KOREAN)
                        return std::nullopt;
                    if (glyph == L'A' || glyph == L'가') {
                        const std::wstring letter(1, glyph);
                        return Sign{kind, {}, letter, Name(kInputMode, letter)};
                    }
                    // The two private AXP mode glyphs need distinct public equivalents.
                    if (glyph == 0xE4D7) glyph = 0xEE43;
                    if (glyph == 0xE4D8) glyph = 0xE982;
                    if (glyph == 0xE5BF) glyph = 0xE765;
                    return Sign{kind, std::wstring(1, glyph), {}, Say(kInputMode)};
                }
                return std::nullopt;
            case Kind::kLanguage: {
                auto sign = Language(layout_);
                // Explorer can publish the new layout before its old language glyph is replaced.
                const auto glyph = badges_.Glyph(Role::kLanguage);
                const auto language = PRIMARYLANGID(LOWORD(ULONG_PTR(layout_)));
                if ((glyph == 0xE88B && language == LANG_KOREAN) ||
                    ((glyph == 0xE88C || glyph == 0xE88D) && language == LANG_CHINESE) ||
                    (glyph == 0xEC45 && language == LANG_JAPANESE)) {
                    sign.glyph.assign(1, glyph);
                    sign.text.clear();
                }
                return sign;
            }
            case Kind::kNetwork:
                return Network();
            case Kind::kVolume:
                return Volume();
            case Kind::kBattery:
                return Battery();
            case Kind::kBell:
                break;
        }
        const auto glyph = badges_.Glyph(Role::kClock);
        const bool full = shell_signs::Full(glyph);
        if (shared_->whenNew && !full) return std::nullopt;
        const bool quiet = glyph ? shell_signs::Quiet(glyph) : Quiet();
        auto label = Name(kBell, quiet ? Say(kQuiet) : L"");
        if (glyph) label += std::wstring(L", ") + Say(full ? kNewAlerts : kNoAlerts);
        return Sign{kind, glyph ? std::wstring(1, glyph) : quiet ? L"\xE7ED" : L"\xEA8F", {}, std::move(label)};
    }

    static Sign Language(HKL layout) {
        wchar_t shortName[16] = L"", name[128] = L"", locale[LOCALE_NAME_MAX_LENGTH] = L"";
        LCIDToLocaleName(MAKELCID(LOWORD(ULONG_PTR(layout)), SORT_DEFAULT), locale, ARRAYSIZE(locale), 0);
        GetLocaleInfoEx(locale, LOCALE_SISO639LANGNAME, shortName, ARRAYSIZE(shortName));
        GetLocaleInfoEx(locale, LOCALE_SLOCALIZEDDISPLAYNAME, name, ARRAYSIZE(name));
        CharUpperW(shortName);
        return {Kind::kLanguage, {}, shortName, name};
    }

    Sign Network() {
        VARIANT_BOOL joined = VARIANT_FALSE, online = VARIANT_FALSE;
        // Its service may have started anew since the last time.
        for (int i = 0; i < 2; i++) {
            if (!networks_ && !JoinNetworks()) break;
            if (SUCCEEDED(networks_->IsConnected(&joined)) && SUCCEEDED(networks_->IsConnectedToInternet(&online)))
                break;
            joined = online = VARIANT_FALSE;
            LeaveNetworks();
        }
        const wchar_t* state = online ? Say(kConnected) : joined ? Say(kNoInternet) : Say(kNotConnected);
        wchar_t symbol = online ? 0xF385 : 0xF384;
        try {
            if (!connectivity_) {
                connectivity_ = wnc::NetworkInformation::NetworkStatusChanged(
                    winrt::auto_revoke, [shared = shared_](auto&&) { shared->Tell(Bit(Kind::kNetwork)); });
            }
        } catch (const winrt::hresult_error&) {
            // Network List Manager can still wake us if status notifications aren't available.
        }
        const auto network = badges_.Glyph(Role::kQuick);
        if (!online && shell_signs::Airplane(network))
            return {Kind::kNetwork, L"\xE709", {}, Name(kNetwork, Say(kAirplane))};
        try {
            // No SSID or account name. A signal is reported as bars, not as a measured percentage.
            if (const auto profile = wnc::NetworkInformation::GetInternetConnectionProfile()) {
                if (profile.IsWlanConnectionProfile() || profile.IsWwanConnectionProfile()) {
                    const bool wifi = profile.IsWlanConnectionProfile();
                    const auto bars = profile.GetSignalBars();
                    const auto level = bars ? std::clamp<int>(bars.Value(), 0, 5) : -1;
                    if (online) {
                        if (!wifi && network == 0xEC1E)  // SignalRoaming replaces the cellular bars.
                            symbol = network;
                        else if (level == 0)
                            symbol = 0xE871;
                        else if (wifi && level > 0)
                            symbol = level >= 4 ? 0xE701 : wchar_t(0xE871 + level);
                        else if (level > 0)
                            symbol = wchar_t(0xE86B + level);
                    }
                    const auto link = wifi ? L"Wi-Fi" : Say(kMobileData);
                    auto label = Name(kNetwork, std::wstring(link) + L", " + state);
                    if (level >= 0 && online) label += L", " + std::to_wstring(level) + L"/5";
                    return {Kind::kNetwork, std::wstring(1, symbol), {}, std::move(label)};
                }
                if (const auto adapter = profile.NetworkAdapter();
                    adapter && adapter.IanaInterfaceType() == 6 && online)
                    return {Kind::kNetwork, L"\xE839", {}, Name(kNetwork, Say(kWired))};
            }
        } catch (const winrt::hresult_error&) {
            // Network List Manager still distinguishes the offline and local-only cases.
        }
        return {Kind::kNetwork, std::wstring(1, symbol), {}, Name(kNetwork, state)};
    }
    bool JoinNetworks() {
        if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(networks_.put()))))
            return false;
        if (auto points = networks_.try_as<IConnectionPointContainer>();
            points && SUCCEEDED(points->FindConnectionPoint(__uuidof(INetworkListManagerEvents), changes_.put())) &&
            FAILED(changes_->Advise(static_cast<INetworkListManagerEvents*>(sink_.get()), &advised_)))
            changes_ = nullptr;
        return true;
    }
    void LeaveNetworks() {
        if (changes_) changes_->Unadvise(advised_);
        changes_ = nullptr;
        networks_ = nullptr;
    }

    // Reading a level, including after a wheel step, never writes back.
    Sign Volume() {
        float level = 0;
        BOOL mute = TRUE;
        bool there = false;
        // A device that was taken out no longer answers, and another one may have come in its place.
        for (int i = 0; i < 2 && !there; i++) {
            if (!volume_ && !JoinSpeakers()) break;
            there = SUCCEEDED(volume_->GetMasterVolumeLevelScalar(&level)) && SUCCEEDED(volume_->GetMute(&mute));
            if (!there) LeaveSpeakers();
        }
        if (!there) return {Kind::kVolume, L"\xEA85", {}, Name(kVolume, Say(kNoOutput))};
        const int percent = int(std::lround(level * 100));
        const wchar_t* glyph = mute           ? L"\xE74F"
                               : !percent     ? L"\xE992"
                               : percent < 34 ? L"\xE993"
                               : percent < 67 ? L"\xE994"
                                              : L"\xE995";
        return {Kind::kVolume, glyph, {}, Name(kVolume, mute ? Say(kMuted) : Percent(percent))};
    }
    bool JoinSpeakers() {
        if (!devices_) {
            if (FAILED(
                    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(devices_.put()))))
                return false;
            devices_->RegisterEndpointNotificationCallback(sink_.get());
        }
        const auto generation = shared_->changed.load();
        com_ptr<IMMDevice> device;
        if (FAILED(devices_->GetDefaultAudioEndpoint(eRender, eMultimedia, device.put())) ||
            FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, volume_.put_void())))
            return false;
        volume_->RegisterControlChangeNotify(sink_.get());
        std::lock_guard held(shared_->gate);
        shared_->speakers = volume_;
        shared_->connected = generation;
        return true;
    }
    void LeaveSpeakers() {
        if (!volume_) return;
        {
            std::lock_guard held(shared_->gate);
            ++shared_->changed;
            shared_->speakers = nullptr;
            shared_->volume = {};
        }
        volume_->UnregisterControlChangeNotify(sink_.get());
        volume_ = nullptr;
    }

    static std::optional<Sign> Battery() {
        constexpr BYTE kNone = 128, kUnknown = 255;
        SYSTEM_POWER_STATUS power{};
        if (!GetSystemPowerStatus(&power) || power.BatteryLifePercent > 100) return std::nullopt;
        // The unknown sentinel sets every bit, including both "no battery" and "charging".
        const BYTE flags = power.BatteryFlag == kUnknown ? 0 : power.BatteryFlag;
        if (flags & kNone) return std::nullopt;
        const int percent = power.BatteryLifePercent;
        const bool plugged = power.ACLineStatus == 1;
        const bool charging = plugged && (flags & 8) != 0;
        const bool saver = !plugged && power.SystemStatusFlag == 1;
        const auto step = percent / 10;
        const wchar_t glyph = saver ? (step >= 9 ? wchar_t(0xEA94 + step - 9) : wchar_t(0xE863 + step))
                                    : wchar_t((charging ? 0xEBAB : 0xEBA0) + step);
        auto label = Name(kBattery, Percent(percent));
        if (plugged || saver)
            label += std::wstring(L", ") + Say(saver ? kSavingBattery : charging ? kCharging : kOnPower);
        return Sign{Kind::kBattery, std::wstring(1, glyph), {}, std::move(label)};
    }

    // Whether notifications come without a banner. Windows 10 does not say.
    bool Quiet() {
        try {
            if (!notifications_) {
                notifications_ = wun::ToastNotificationManager::GetDefault();
                quietChanged_ = notifications_.NotificationModeChanged(
                    winrt::auto_revoke, [shared = shared_](auto&&, auto&&) { shared->Tell(Bit(Kind::kBell)); });
            }
            return notifications_.NotificationMode() != wun::ToastNotificationMode::Unrestricted;
        } catch (const winrt::hresult_error&) {
            return false;
        }
    }

    std::shared_ptr<Shared> shared_;
    winrt::com_ptr<Sink> sink_;
    std::array<std::optional<Sign>, kKinds> signs_;
    Uses microphone_{L"microphone"}, location_{L"location"};
    NativeButtons badges_{sink_};
    HKL layout_ = nullptr;
    bool mic_ = false, locationOn_ = false, combined_ = false;
    wnc::NetworkInformation::NetworkStatusChanged_revoker connectivity_;
    com_ptr<IMMDeviceEnumerator> devices_;
    com_ptr<IAudioEndpointVolume> volume_;
    com_ptr<INetworkListManager> networks_;
    com_ptr<IConnectionPoint> changes_;
    DWORD advised_ = 0;
    wun::ToastNotificationManagerForUser notifications_{nullptr};
    wun::ToastNotificationManagerForUser::NotificationModeChanged_revoker quietChanged_;
};

void Follow(const std::shared_ptr<Shared>& shared) {
    Reader reader(shared);
    std::optional<std::vector<Sign>> told;
    for (uint32_t news = kAll; !shared->stop; news = reader.Wait()) {
        if (!news) continue;
        std::vector<Sign> now = reader.Read(news);
        if (told != now) {
            std::lock_guard held(shared->gate);
            // One message is enough for all that comes before it is answered.
            if (shared->latest || PostMessageW(shared->host, kMsgSigns, 0, 0)) {
                shared->latest = now;
                told = std::move(now);
            }
        }
        SetEvent(shared->first);
        // What changes now and then is shown at once. More of it, as from a slider, waits for its turn.
        Sleep(kApartMs);
    }
}

DWORD WINAPI Work(void* given) {
    const std::unique_ptr<std::shared_ptr<Shared>> shared(static_cast<std::shared_ptr<Shared>*>(given));
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 0;
    Follow(*shared);
    CoUninitialize();
    return 0;
}

// Reading the UI Automation tree can outlast a gesture. Use the same MTA and endpoint
// as the reader, but never make a wheel turn wait for the tree or block the UI thread.
void CALLBACK TurnSpeakers(PTP_CALLBACK_INSTANCE, void* given) {
    const std::unique_ptr<std::shared_ptr<Shared>> owner(static_cast<std::shared_ptr<Shared>*>(given));
    const auto& shared = *owner;
    const bool ready = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    bool refresh = false;
    for (;;) {
        com_ptr<IAudioEndpointVolume> speakers;
        uint64_t generation;
        int steps;
        {
            std::lock_guard held(shared->gate);
            steps = shared->volume.Take(GetTickCount64());
            generation = shared->connected;
            if (!steps || !ready || shared->stop || !shared->speakers || generation != shared->changed) {
                shared->turning = false;
                break;
            }
            speakers = shared->speakers;
        }
        while (steps && !shared->stop && generation == shared->changed) {
            refresh = true;
            if (FAILED(steps > 0 ? speakers->VolumeStepUp(nullptr) : speakers->VolumeStepDown(nullptr))) break;
            steps += steps > 0 ? -1 : 1;
        }
    }
    if (refresh && !shared->stop) shared->Tell(Bit(Kind::kVolume));
    if (ready) CoUninitialize();
}

uint32_t Wanted(const Options& o) {
    const std::pair<bool, Kind> shown[] = {
        {o.microphone, Kind::kMicrophone}, {o.location, Kind::kLocation}, {o.studio, Kind::kStudio},
        {o.recall, Kind::kRecall},         {o.copilot, Kind::kCopilot},   {o.languageExtras, Kind::kMode},
        {o.language, Kind::kLanguage},     {o.network, Kind::kNetwork},   {o.volume, Kind::kVolume},
        {o.battery, Kind::kBattery},       {o.bell, Kind::kBell},
    };
    uint32_t wanted = 0;
    for (const auto& [on, kind] : shown)
        if (on) wanted |= Bit(kind);
    return wanted;
}

}  // namespace

void Configure(HWND host, const Options& options, std::vector<Sign>& signs) {
    const uint32_t wanted = Wanted(options);
    if (g_shared && g_shared->wanted == wanted && g_shared->whenNew == options.bellWhenNew) return;
    // A slow shell read can finish on its own snapshot. Take only reads the active worker's results.
    Stop(false);
    std::erase_if(signs, [wanted](const Sign& sign) { return !(wanted & Bit(sign.kind)); });
    if (!wanted) return;
    auto shared = std::make_shared<Shared>();
    if (!shared->wake || !shared->first) return;
    shared->host = host;
    shared->wanted = wanted;
    shared->native = options.launches && (wanted & kShellContent);
    shared->whenNew = options.bellWhenNew;
    auto* given = new std::shared_ptr<Shared>(shared);
    g_thread = CreateThread(nullptr, 0, Work, given, 0, nullptr);
    if (!g_thread) {
        delete given;
        return;
    }
    g_shared = std::move(shared);
    if (wanted & Bit(Kind::kBattery)) {
        g_power[0] =
            RegisterPowerSettingNotification(host, &GUID_BATTERY_PERCENTAGE_REMAINING, DEVICE_NOTIFY_WINDOW_HANDLE);
        g_power[1] = RegisterPowerSettingNotification(host, &GUID_ACDC_POWER_SOURCE, DEVICE_NOTIFY_WINDOW_HANDLE);
        g_power[2] = RegisterPowerSettingNotification(host, &kPowerSaving, DEVICE_NOTIFY_WINDOW_HANDLE);
    }
}

void Stop(bool wait) {
    if (!g_thread) return;
    for (HPOWERNOTIFY& power : g_power)
        if (power) UnregisterPowerSettingNotification(std::exchange(power, nullptr));
    g_shared->stop = true;
    SetEvent(g_shared->wake);
    if (wait) WaitForSingleObject(g_thread, kLeaveMs);
    CloseHandle(std::exchange(g_thread, nullptr));
    g_shared = nullptr;
}

bool Take(std::vector<Sign>& signs, DWORD firstMs) {
    if (!g_shared) return false;
    if (firstMs) WaitForSingleObject(g_shared->first, firstMs);
    std::lock_guard held(g_shared->gate);
    if (!g_shared->latest) return false;
    signs = std::move(*g_shared->latest);
    g_shared->latest.reset();
    return true;
}

void StepVolume(int steps) {
    if (!steps || !g_shared || !(g_shared->wanted & Bit(Kind::kVolume))) return;
    std::lock_guard held(g_shared->gate);
    if (g_shared->stop || !g_shared->speakers || g_shared->connected != g_shared->changed) return;
    g_shared->volume.Add(steps, GetTickCount64());
    if (g_shared->turning) return;
    auto* given = new std::shared_ptr<Shared>(g_shared);
    g_shared->turning = TrySubmitThreadpoolCallback(TurnSpeakers, given, nullptr);
    if (!g_shared->turning) {
        delete given;
        g_shared->volume = {};
    }
}

void Look(Kind kind) {
    if (g_shared) g_shared->Tell(Bit(kind));
}

void Activated() {
    if (g_shared) g_shared->Tell(kActivation);
}

void Look() {
    if (g_shared) g_shared->Tell(kAll);
}

const wchar_t* Opens(Kind kind) {
    if (Quick(kind)) return L"ms-actioncenter:controlcenter/&showFooter=true";  // Windows' quick settings
    return kind == Kind::kBell ? launcher::kNotifications : Settings(kind);
}

const wchar_t* Settings(Kind kind) {
    switch (kind) {
        case Kind::kMicrophone:
            return L"ms-settings:privacy-microphone";
        case Kind::kLocation:
            return L"ms-settings:privacy-location";
        case Kind::kNetwork:
            return L"ms-settings:network-status";
        case Kind::kVolume:
            return L"ms-settings:sound";
        case Kind::kBattery:
            return L"ms-settings:batterysaver";
        case Kind::kBell:
            return L"ms-settings:notifications";
        case Kind::kStudio:
            return L"ms-settings:camera";
        case Kind::kRecall:
            return L"ms-settings:privacy-snapshots";
        case Kind::kCopilot:
            return L"ms-settings:appsfeatures";
        case Kind::kMode:
        case Kind::kLanguage:
            break;
    }
    return L"ms-settings:regionlanguage";
}

}  // namespace own::system_signs
