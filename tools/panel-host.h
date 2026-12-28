// SPDX-License-Identifier: GPL-3.0-only
//
// What an add-on's scenes file and the picture host (panel-host.cpp) share. The scenes file is
// compiled right after the mod's source, in the same unit, so it sees everything in the mod's
// unnamed namespace: it fills in made-up state and calls the mod's own page builders. It
// defines the two functions below, Restyle and Scenes.
//
// A scene never starts the mod: no Wh_Mod* call, no timer, thread, hook or device. The host ends
// the run when one is reached (kRefused in panel-host.cpp). A mod whose page builder starts one
// needs a function that builds the page from given state alone.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include <winrt/Windows.UI.Xaml.h>

#include "dew_shade.h"

namespace panel {

// One picture: an element the mod built, laid over the painted backdrop, and the shadows of its
// window as a DewShade casts them. With no colours it casts none.
struct Shot {
    winrt::Windows::UI::Xaml::FrameworkElement element{nullptr};
    bloom::DewShadows shade{};
    bloom::DewForm form{};
};

struct Scene {
    std::wstring name;  // the first part of its pictures' file names
    std::function<Shot()> build;
};

// Defined by the scenes file. Restyle has the mod read its look again: the host has just set
// pill.uiStyle, pill.theme and pill.glass, and Bloom's settings.json holds the run's accent.
// Each scene is then built once for that look.
void Restyle();
std::vector<Scene> Scenes();

// A setting of the mod for the pictures from here on ("1" and "0" for a switch). Without one the
// mod gets the default its settings block gives.
void Set(const std::wstring& name, const std::wstring& value);

}  // namespace panel
