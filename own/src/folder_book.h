// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "folder_mail.h"
#include "folder_view.h"

namespace own::folder_book {

// A compact copy of the bar's order. No window title, image or transient task button is a pin.
struct Card {
    std::wstring id, name, path, launch, members;
    bool folder = false;
    std::wstring program;  // of the window of an app that is not pinned
    bool operator==(const Card&) const = default;
};

struct View {
    std::vector<Card> pins, loose;
    unsigned generation = 0;
    bool ready = false;
    bool operator==(const View&) const = default;
};

struct Options {
    std::wstring data, root, newName, runningName;
    int pixels = 32;
    bool dark = true, running = true;
};

enum class Action { kCombine, kSort, kTransfer, kExtract, kKeep, kDissolve, kMove, kUnpin };

struct Gesture {
    Action action;
    std::wstring from, to;
    app_menu::Folder view;  // order displayed by the page, before any dragging
    size_t member = 0, dest = 0;
    bool after = false;
    HWND window = nullptr;  // only for an app in the running folder
    DWORD process = 0;
    UINT_PTR arrival = 0;
};

struct Change {
    std::vector<pins::Entry> order;
    std::vector<App> details;            // newly materialized pins, ready for the first layout
    std::vector<std::wstring> replaced;  // local versions for which this edit built a successor
};

struct Folder {
    std::wstring id;
    app_menu::Folder view;
    std::vector<std::wstring> keys;
    std::vector<ULONGLONG> stamps;
    ExtraEntries extras;
    bool operator==(const Folder&) const = default;
};

// All functions that read files run off the message thread. A preparation creates immutable
// link copies, never edits the old folders, and becomes visible only on a successful pin save.
struct Book {
    unsigned generation = 0;
    std::vector<Card> pins;
    std::vector<Folder> folders;
    bool valid = false;
    bool operator==(const Book&) const = default;
};

Book Read(const View& view, const Options* scope = nullptr);
folder_mail::State State(const Options& options, const View& view, const Book& book);
std::optional<Change> Prepare(const Options& options,
                              const View& view,
                              const Book& book,
                              const folder_mail::Command& command);
std::optional<Change> Prepare(const Options& options, const View& view, const Book& book, const Gesture& gesture);

}  // namespace own::folder_book
