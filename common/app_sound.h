// SPDX-License-Identifier: GPL-3.0-only
// The sound of one program: how loud it is now, its volume and mute in Windows' volume mixer, and the devices it plays
// on or records from. Core Audio, on a thread of its own with COM (MTA): every call here may wait for Windows' audio
// service. Nothing is recorded or listened to; what is read of a sound is the one number Windows' own meters show.
#pragma once

#include <windows.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bloom::sound {

using Microsoft::WRL::ComPtr;

enum class Way { kOut, kIn };  // what is heard, and what is spoken into

struct Device {
    std::wstring id, name;
    bool worn = false;    // headphones or a headset
    bool chosen = false;  // Windows' default one
};

namespace impl {

// propkeydef.h defines these only in a unit that includes initguid.h first
inline constexpr PROPERTYKEY kFriendlyName{
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14};
inline constexpr PROPERTYKEY kFormFactor{{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}},
                                         0};

// The undocumented interface Windows' own sound page picks a device with. Only the last of these is called; the ten
// before it keep its place.
struct IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR id, ERole role) = 0;
};
inline constexpr GUID kPolicyInterface{0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}};
inline constexpr GUID kPolicyConfig{0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

// IAudioMeterInformation, which the compiler's headers only name. Of its methods the first is called.
struct IMeter : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
};
inline constexpr GUID kMeterInterface{0xc02216f6, 0x8c67, 0x4b5b, {0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64}};

inline EDataFlow Flow(Way way) {
    return way == Way::kOut ? eRender : eCapture;
}

inline ComPtr<IMMDeviceEnumerator> Enumerator() {
    ComPtr<IMMDeviceEnumerator> all;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(all.GetAddressOf()));
    return all;
}

inline std::wstring IdOf(IMMDevice* device) {
    PWSTR id = nullptr;
    if (!device || FAILED(device->GetId(&id)) || !id) return {};
    std::wstring out = id;
    CoTaskMemFree(id);
    return out;
}

template <class F>
void EachDevice(Way way, F&& each) {
    auto all = Enumerator();
    ComPtr<IMMDeviceCollection> found;
    UINT n = 0;
    if (!all || FAILED(all->EnumAudioEndpoints(Flow(way), DEVICE_STATE_ACTIVE, found.GetAddressOf())) ||
        FAILED(found->GetCount(&n)))
        return;
    for (UINT i = 0; i < n; i++) {
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(found->Item(i, device.GetAddressOf()))) each(device.Get());
    }
}

inline Device Named(IMMDevice* device) {
    Device out;
    out.id = IdOf(device);
    ComPtr<IPropertyStore> store;
    if (FAILED(device->OpenPropertyStore(STGM_READ, store.GetAddressOf()))) return out;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(store->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal)
        out.name = value.pwszVal;
    PropVariantClear(&value);
    if (SUCCEEDED(store->GetValue(kFormFactor, &value)) && value.vt == VT_UI4)
        out.worn = value.ulVal == Headphones || value.ulVal == Headset;
    PropVariantClear(&value);
    return out;
}

}  // namespace impl

// Windows' default device for calls where that is another one than for the rest: Discord follows that one.
inline std::wstring DefaultDevice(Way way, ERole role = eConsole) {
    auto all = impl::Enumerator();
    ComPtr<IMMDevice> device;
    if (!all || FAILED(all->GetDefaultAudioEndpoint(impl::Flow(way), role, device.GetAddressOf()))) return {};
    return impl::IdOf(device.Get());
}

// The devices that are there and on.
inline std::vector<Device> Devices(Way way) {
    std::vector<Device> out;
    const std::wstring chosen = DefaultDevice(way);
    impl::EachDevice(way, [&](IMMDevice* device) {
        Device d = impl::Named(device);
        d.chosen = !d.id.empty() && d.id == chosen;
        if (!d.id.empty()) out.push_back(std::move(d));
    });
    return out;
}

// Makes a device Windows' default for everything, as its sound page does.
inline bool ChooseDevice(const std::wstring& id) {
    ComPtr<impl::IPolicyConfig> pc;
    if (id.empty() || FAILED(CoCreateInstance(impl::kPolicyConfig, nullptr, CLSCTX_ALL, impl::kPolicyInterface,
                                              reinterpret_cast<void**>(pc.GetAddressOf()))))
        return false;
    bool done = true;
    for (ERole role : {eConsole, eMultimedia, eCommunications})
        done &= SUCCEEDED(pc->SetDefaultEndpoint(id.c_str(), role));
    return done;
}

// What the programs `ours` answers for play (or record), as the volume mixer has it. Made anew when it is asked for:
// a program begins another session when its device changes.
class Voice {
public:
    using Ours = std::function<bool(DWORD process)>;

    static Voice Of(Way way, const Ours& ours) {
        Voice voice;
        impl::EachDevice(way, [&](IMMDevice* device) {
            ComPtr<IAudioSessionManager2> manager;
            ComPtr<IAudioSessionEnumerator> sessions;
            int n = 0;
            if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr,
                                        reinterpret_cast<void**>(manager.GetAddressOf()))) ||
                FAILED(manager->GetSessionEnumerator(sessions.GetAddressOf())) || FAILED(sessions->GetCount(&n)))
                return;
            for (int i = 0; i < n; i++) {
                ComPtr<IAudioSessionControl> any;
                One one;
                DWORD process = 0;
                AudioSessionState state = AudioSessionStateExpired;
                if (FAILED(sessions->GetSession(i, any.GetAddressOf())) || FAILED(any.As(&one.control)) ||
                    FAILED(one.control->GetState(&state)) || state == AudioSessionStateExpired ||
                    one.control->IsSystemSoundsSession() == S_OK || FAILED(one.control->GetProcessId(&process)) ||
                    !process || !ours(process) || FAILED(any.As(&one.volume)))
                    continue;
                any->QueryInterface(impl::kMeterInterface, reinterpret_cast<void**>(one.meter.GetAddressOf()));
                one.plays = state == AudioSessionStateActive;
                one.device = impl::IdOf(device);
                voice.all_.push_back(std::move(one));
            }
        });
        // what sounds now first: a session of another device may be left from before
        std::ranges::stable_partition(voice.all_, [](const One& one) { return one.plays; });
        return voice;
    }

    explicit operator bool() const { return !all_.empty(); }

    // Where it sounds.
    std::wstring DeviceId() const { return all_.empty() ? std::wstring() : all_.front().device; }

    // Only when all of it is.
    bool Muted() const {
        for (const One& one : all_) {
            BOOL muted = FALSE;
            if (FAILED(one.volume->GetMute(&muted)) || !muted) return false;
        }
        return !all_.empty();
    }

    // Whether it is as asked now.
    bool Mute(bool muted) const {
        for (const One& one : all_) one.volume->SetMute(muted, nullptr);
        return !all_.empty() && Muted() == muted;
    }

    // Keep only the sessions this press muted. Others may have been muted before the call.
    void SilenceInto(Voice& changed) const {
        changed.all_.reserve(changed.all_.size() + all_.size());
        for (const One& one : all_) {
            BOOL off = TRUE;
            if (FAILED(one.volume->GetMute(&off)) || off) continue;
            changed.all_.push_back(one);
            if (FAILED(one.volume->SetMute(TRUE, nullptr))) changed.all_.pop_back();
        }
    }

    std::optional<float> Volume() const {
        float level = 0;
        if (all_.empty() || FAILED(all_.front().volume->GetMasterVolume(&level))) return std::nullopt;
        return level;
    }

    void SetVolume(float level) const {
        for (const One& one : all_) one.volume->SetMasterVolume(std::clamp(level, 0.0f, 1.0f), nullptr);
    }

    // How loud it is at this moment, 0 to 1; nothing where Windows has no meter for it.
    std::optional<float> Peak() const {
        std::optional<float> most;
        for (const One& one : all_) {
            float peak = 0;
            if (one.meter && SUCCEEDED(one.meter->GetPeakValue(&peak))) most = std::max(most.value_or(0), peak);
        }
        return most;
    }

private:
    struct One {
        ComPtr<IAudioSessionControl2> control;
        ComPtr<ISimpleAudioVolume> volume;
        ComPtr<impl::IMeter> meter;
        std::wstring device;
        bool plays = false;
    };
    std::vector<One> all_;
};

// Where a gauge stands for a peak: a voice is some -40 to -10 dB, so the gauge runs along decibels.
inline double Loudness(float peak) {
    constexpr double kQuiet = -50;
    return peak > 0 ? std::clamp(1 - 20 * std::log10(double(peak)) / kQuiet, 0.0, 1.0) : 0;
}

}  // namespace bloom::sound
