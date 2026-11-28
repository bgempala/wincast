#include "engine/AppShortcuts.h"
#include "utils/StringUtil.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace Wincast::Engine::AppShortcuts {

namespace {

struct Raw { const wchar_t* group; const wchar_t* name; const wchar_t* keys; };
struct RawApp { const wchar_t* title; const wchar_t* exes; const Raw* list; size_t count; };

// Default shortcuts (Windows) of popular apps. Only keys that are the app's documented defaults; nothing that
// closes, quits or deletes on its own.

const Raw kBrowser[] = {
    { L"Tabs", L"New tab", L"ctrl+t" }, { L"Tabs", L"Reopen closed tab", L"ctrl+shift+t" }, { L"Tabs", L"Next tab", L"ctrl+tab" },
    { L"Tabs", L"Previous tab", L"ctrl+shift+tab" }, { L"Tabs", L"New window", L"ctrl+n" },
    { L"Page", L"Back", L"alt+left" }, { L"Page", L"Forward", L"alt+right" }, { L"Page", L"Reload", L"f5" }, { L"Page", L"Reload, skip the cache", L"ctrl+f5" },
    { L"Page", L"Find on page", L"ctrl+f" }, { L"Page", L"Zoom in", L"ctrl+=" }, { L"Page", L"Zoom out", L"ctrl+-" }, { L"Page", L"Reset zoom", L"ctrl+0" },
    { L"Page", L"Full screen", L"f11" }, { L"Page", L"Print", L"ctrl+p" }, { L"Page", L"Top of the page", L"home" }, { L"Page", L"Bottom of the page", L"end" },
    { L"Browser", L"Address bar", L"ctrl+l" }, { L"Browser", L"Bookmark this page", L"ctrl+d" }, { L"Browser", L"Bookmarks bar", L"ctrl+shift+b" },
    { L"Browser", L"History", L"ctrl+h" }, { L"Browser", L"Downloads", L"ctrl+j" }, { L"Browser", L"Developer tools", L"f12" },
};

const Raw kExplorer[] = {
    { L"Files", L"Rename", L"f2" }, { L"Files", L"New folder", L"ctrl+shift+n" }, { L"Files", L"Properties", L"alt+enter" },
    { L"Files", L"Select all", L"ctrl+a" }, { L"Files", L"Copy", L"ctrl+c" }, { L"Files", L"Cut", L"ctrl+x" }, { L"Files", L"Paste", L"ctrl+v" }, { L"Files", L"Undo", L"ctrl+z" },
    { L"Go", L"Back", L"alt+left" }, { L"Go", L"Forward", L"alt+right" }, { L"Go", L"Folder above", L"alt+up" }, { L"Go", L"Address bar", L"alt+d" },
    { L"Go", L"Search", L"ctrl+e" }, { L"Go", L"Refresh", L"f5" },
    { L"Window", L"New window", L"ctrl+n" }, { L"Window", L"New tab", L"ctrl+t" }, { L"Window", L"Next tab", L"ctrl+tab" },
    { L"View", L"Preview pane", L"alt+p" }, { L"View", L"Details pane", L"alt+shift+p" }, { L"View", L"Large icons", L"ctrl+shift+2" }, { L"View", L"Details", L"ctrl+shift+6" },
};

const Raw kResolve[] = {   // the defaults, for when Resolve's own keyboard settings can't be read
    { L"Playback", L"Play / stop", L"space" }, { L"Playback", L"Play reverse", L"j" }, { L"Playback", L"Stop", L"k" }, { L"Playback", L"Play forward", L"l" },
    { L"Playback", L"Previous edit", L"up" }, { L"Playback", L"Next edit", L"down" }, { L"Playback", L"Previous marker", L"shift+up" }, { L"Playback", L"Next marker", L"shift+down" },
    { L"Playback", L"Previous keyframe", L"[" }, { L"Playback", L"Next keyframe", L"]" },
    { L"Mark", L"Mark in", L"i" }, { L"Mark", L"Mark out", L"o" }, { L"Mark", L"Add marker", L"m" }, { L"Mark", L"Add flag", L"g" },
    { L"Edit", L"Selection mode", L"a" }, { L"Edit", L"Blade edit mode", L"b" }, { L"Edit", L"Trim edit mode", L"t" }, { L"Edit", L"Dynamic trim mode", L"w" },
    { L"Edit", L"Razor (split at the playhead)", L"ctrl+b" }, { L"Edit", L"Ripple cut", L"ctrl+shift+x" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" },
    { L"Edit", L"Snapping", L"n" }, { L"Edit", L"Linked selection", L"ctrl+shift+l" }, { L"Edit", L"Match frame", L"f" },
    { L"Edit", L"Add transition", L"ctrl+t" }, { L"Edit", L"Add video transition", L"alt+t" }, { L"Edit", L"Add audio transition", L"shift+t" },
    { L"Edit", L"Insert", L"f9" }, { L"Edit", L"Overwrite", L"f10" }, { L"Edit", L"Replace", L"f11" }, { L"Edit", L"Place on top", L"f12" }, { L"Edit", L"Append at end", L"shift+f12" },
    { L"Clip", L"Retime controls", L"ctrl+r" }, { L"Clip", L"Freeze frame", L"shift+r" },
    { L"View", L"Zoom in", L"ctrl+=" }, { L"View", L"Zoom out", L"ctrl+-" }, { L"View", L"Zoom to fit", L"shift+z" },
    { L"File", L"Save project", L"ctrl+s" }, { L"File", L"Import media", L"ctrl+i" },
};

const Raw kPremiere[] = {
    { L"Playback", L"Play / stop", L"space" }, { L"Playback", L"Play reverse", L"j" }, { L"Playback", L"Stop", L"k" }, { L"Playback", L"Play forward", L"l" },
    { L"Playback", L"Previous edit point", L"up" }, { L"Playback", L"Next edit point", L"down" },
    { L"Mark", L"Mark in", L"i" }, { L"Mark", L"Mark out", L"o" }, { L"Mark", L"Add marker", L"m" },
    { L"Tools", L"Selection tool", L"v" }, { L"Tools", L"Razor tool", L"c" }, { L"Tools", L"Ripple edit tool", L"b" }, { L"Tools", L"Rolling edit tool", L"n" },
    { L"Tools", L"Rate stretch tool", L"r" }, { L"Tools", L"Slip tool", L"y" }, { L"Tools", L"Slide tool", L"u" }, { L"Tools", L"Pen tool", L"p" },
    { L"Tools", L"Hand tool", L"h" }, { L"Tools", L"Track select forward", L"a" },
    { L"Edit", L"Add edit", L"ctrl+k" }, { L"Edit", L"Add edit to all tracks", L"ctrl+shift+k" }, { L"Edit", L"Ripple trim previous to playhead", L"q" },
    { L"Edit", L"Ripple trim next to playhead", L"w" }, { L"Edit", L"Default video transition", L"ctrl+d" }, { L"Edit", L"Default audio transition", L"ctrl+shift+d" },
    { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" }, { L"Edit", L"Snap", L"s" },
    { L"View", L"Zoom in", L"=" }, { L"View", L"Zoom out", L"-" }, { L"View", L"Zoom to sequence", L"\\" }, { L"View", L"Maximize panel", L"`" },
    { L"File", L"Save", L"ctrl+s" }, { L"File", L"Export media", L"ctrl+m" }, { L"File", L"Import", L"ctrl+i" },
};

const Raw kAfterEffects[] = {
    { L"Playback", L"Preview", L"space" }, { L"Playback", L"Previous frame", L"pageup" }, { L"Playback", L"Next frame", L"pagedown" },
    { L"Playback", L"Start of the comp", L"home" }, { L"Playback", L"End of the comp", L"end" },
    { L"Playback", L"Previous keyframe", L"j" }, { L"Playback", L"Next keyframe", L"k" }, { L"Playback", L"Work area start", L"b" }, { L"Playback", L"Work area end", L"n" },
    { L"Layer", L"Position", L"p" }, { L"Layer", L"Scale", L"s" }, { L"Layer", L"Rotation", L"r" }, { L"Layer", L"Opacity", L"t" }, { L"Layer", L"Anchor point", L"a" },
    { L"Layer", L"Show keyframes", L"u" }, { L"Layer", L"Split layer", L"ctrl+shift+d" }, { L"Layer", L"Duplicate", L"ctrl+d" }, { L"Layer", L"Pre-compose", L"ctrl+shift+c" },
    { L"Layer", L"Trim in to the playhead", L"alt+[" }, { L"Layer", L"Trim out to the playhead", L"alt+]" },
    { L"Layer", L"New solid", L"ctrl+y" }, { L"Layer", L"New adjustment layer", L"ctrl+alt+y" },
    { L"Keyframes", L"Easy ease", L"f9" },
    { L"Tools", L"Selection tool", L"v" }, { L"Tools", L"Rotation tool", L"w" }, { L"Tools", L"Pen tool", L"g" }, { L"Tools", L"Type tool", L"ctrl+t" },
    { L"Comp", L"New composition", L"ctrl+n" }, { L"Comp", L"Composition settings", L"ctrl+k" }, { L"Comp", L"Add to render queue", L"ctrl+m" },
    { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" }, { L"File", L"Save", L"ctrl+s" },
};

const Raw kPhotoshop[] = {
    { L"Tools", L"Move", L"v" }, { L"Tools", L"Marquee", L"m" }, { L"Tools", L"Lasso", L"l" }, { L"Tools", L"Quick selection / magic wand", L"w" },
    { L"Tools", L"Crop", L"c" }, { L"Tools", L"Eyedropper", L"i" }, { L"Tools", L"Brush", L"b" }, { L"Tools", L"Clone stamp", L"s" },
    { L"Tools", L"Eraser", L"e" }, { L"Tools", L"Gradient / paint bucket", L"g" }, { L"Tools", L"Pen", L"p" }, { L"Tools", L"Type", L"t" },
    { L"Tools", L"Hand", L"h" }, { L"Tools", L"Zoom", L"z" },
    { L"Brush", L"Smaller brush", L"[" }, { L"Brush", L"Bigger brush", L"]" }, { L"Brush", L"Swap colours", L"x" }, { L"Brush", L"Default colours", L"d" },
    { L"Layers", L"New layer", L"ctrl+shift+n" }, { L"Layers", L"Layer via copy", L"ctrl+j" }, { L"Layers", L"Merge down", L"ctrl+e" }, { L"Layers", L"Group layers", L"ctrl+g" },
    { L"Edit", L"Free transform", L"ctrl+t" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" },
    { L"Select", L"Select all", L"ctrl+a" }, { L"Select", L"Deselect", L"ctrl+d" }, { L"Select", L"Inverse", L"ctrl+shift+i" },
    { L"Adjust", L"Levels", L"ctrl+l" }, { L"Adjust", L"Curves", L"ctrl+m" }, { L"Adjust", L"Hue / saturation", L"ctrl+u" },
    { L"View", L"Fit on screen", L"ctrl+0" }, { L"View", L"100%", L"ctrl+1" }, { L"View", L"Zoom in", L"ctrl+=" }, { L"View", L"Zoom out", L"ctrl+-" },
    { L"View", L"Hide panels", L"tab" }, { L"View", L"Screen mode", L"f" },
};

const Raw kBlender[] = {
    { L"Object", L"Edit / object mode", L"tab" }, { L"Object", L"Move", L"g" }, { L"Object", L"Rotate", L"r" }, { L"Object", L"Scale", L"s" },
    { L"Object", L"Add", L"shift+a" }, { L"Object", L"Duplicate", L"shift+d" }, { L"Object", L"Join", L"ctrl+j" }, { L"Object", L"Hide", L"h" }, { L"Object", L"Show hidden", L"alt+h" },
    { L"Object", L"Select all", L"a" }, { L"Object", L"Deselect all", L"alt+a" },
    { L"Mesh", L"Extrude", L"e" }, { L"Mesh", L"Loop cut", L"ctrl+r" }, { L"Mesh", L"Inset", L"i" },
    { L"Animation", L"Insert keyframe", L"i" }, { L"Animation", L"Play animation", L"space" }, { L"Animation", L"Previous frame", L"left" }, { L"Animation", L"Next frame", L"right" },
    { L"Animation", L"Start frame", L"shift+left" }, { L"Animation", L"End frame", L"shift+right" },
    { L"View", L"View pie menu", L"`" }, { L"View", L"Shading pie menu", L"z" }, { L"View", L"Sidebar", L"n" }, { L"View", L"Toolbar", L"t" },
    { L"View", L"Maximize area", L"ctrl+space" }, { L"View", L"Camera view", L"num0" }, { L"View", L"Front view", L"num1" }, { L"View", L"Right view", L"num3" }, { L"View", L"Top view", L"num7" },
    { L"View", L"Frame selected", L"numdot" },
    { L"File", L"Render image", L"f12" }, { L"File", L"Save", L"ctrl+s" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" },
};

const Raw kVsCode[] = {
    { L"General", L"Command palette", L"ctrl+shift+p" }, { L"General", L"Quick open a file", L"ctrl+p" }, { L"General", L"Settings", L"ctrl+," },
    { L"View", L"Side bar", L"ctrl+b" }, { L"View", L"Terminal", L"ctrl+`" }, { L"View", L"Explorer", L"ctrl+shift+e" }, { L"View", L"Search in files", L"ctrl+shift+f" },
    { L"View", L"Source control", L"ctrl+shift+g" }, { L"View", L"Extensions", L"ctrl+shift+x" }, { L"View", L"Zoom in", L"ctrl+=" }, { L"View", L"Zoom out", L"ctrl+-" },
    { L"Editor", L"Next editor tab", L"ctrl+pagedown" }, { L"Editor", L"Previous editor tab", L"ctrl+pageup" }, { L"Editor", L"Split editor", L"ctrl+\\" },
    { L"Edit", L"Find", L"ctrl+f" }, { L"Edit", L"Replace", L"ctrl+h" }, { L"Edit", L"Go to line", L"ctrl+g" }, { L"Edit", L"Toggle comment", L"ctrl+/" },
    { L"Edit", L"Format document", L"shift+alt+f" }, { L"Edit", L"Move line up", L"alt+up" }, { L"Edit", L"Move line down", L"alt+down" },
    { L"Edit", L"Copy line down", L"shift+alt+down" }, { L"Edit", L"Select next match", L"ctrl+d" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+y" },
    { L"Code", L"Go to definition", L"f12" }, { L"Code", L"Rename symbol", L"f2" }, { L"Code", L"Run / debug", L"f5" }, { L"File", L"Save", L"ctrl+s" },
};

const Raw kOffice[] = {   // Word, Excel and PowerPoint share these
    { L"File", L"Save", L"ctrl+s" }, { L"File", L"Save as", L"f12" }, { L"File", L"Print", L"ctrl+p" }, { L"File", L"New", L"ctrl+n" },
    { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+y" }, { L"Edit", L"Find", L"ctrl+f" }, { L"Edit", L"Replace", L"ctrl+h" }, { L"Edit", L"Select all", L"ctrl+a" },
    { L"Format", L"Bold", L"ctrl+b" }, { L"Format", L"Italic", L"ctrl+i" }, { L"Format", L"Underline", L"ctrl+u" },
    { L"Review", L"Spelling", L"f7" },
};
const Raw kWord[] = {
    { L"Format", L"Centre", L"ctrl+e" }, { L"Format", L"Align left", L"ctrl+l" }, { L"Format", L"Align right", L"ctrl+r" }, { L"Format", L"Justify", L"ctrl+j" },
    { L"Format", L"Heading 1", L"ctrl+alt+1" }, { L"Format", L"Heading 2", L"ctrl+alt+2" }, { L"Format", L"Bigger text", L"ctrl+shift+." }, { L"Format", L"Smaller text", L"ctrl+shift+," },
    { L"Insert", L"Link", L"ctrl+k" }, { L"Insert", L"Page break", L"ctrl+enter" },
};
const Raw kExcel[] = {
    { L"Cells", L"Edit the cell", L"f2" }, { L"Cells", L"Format cells", L"ctrl+1" }, { L"Cells", L"AutoSum", L"alt+=" }, { L"Cells", L"Today's date", L"ctrl+;" },
    { L"Cells", L"Fill down", L"ctrl+d" }, { L"Cells", L"Fill right", L"ctrl+r" }, { L"Sheets", L"Next sheet", L"ctrl+pagedown" }, { L"Sheets", L"Previous sheet", L"ctrl+pageup" },
    { L"Sheets", L"New sheet", L"shift+f11" }, { L"Data", L"Filter", L"ctrl+shift+l" }, { L"Insert", L"Link", L"ctrl+k" },
};
const Raw kPowerPoint[] = {
    { L"Show", L"Start the slide show", L"f5" }, { L"Show", L"From this slide", L"shift+f5" }, { L"Slides", L"New slide", L"ctrl+m" },
    { L"Slides", L"Duplicate", L"ctrl+d" }, { L"Format", L"Centre", L"ctrl+e" }, { L"Format", L"Group", L"ctrl+g" }, { L"Insert", L"Link", L"ctrl+k" },
};

const Raw kVlc[] = {
    { L"Playback", L"Play / pause", L"space" }, { L"Playback", L"Full screen", L"f" }, { L"Playback", L"Mute", L"m" },
    { L"Playback", L"Volume up", L"ctrl+up" }, { L"Playback", L"Volume down", L"ctrl+down" },
    { L"Seek", L"Back 3 s", L"shift+left" }, { L"Seek", L"Forward 3 s", L"shift+right" }, { L"Seek", L"Back 10 s", L"alt+left" }, { L"Seek", L"Forward 10 s", L"alt+right" },
    { L"Seek", L"Next frame", L"e" }, { L"Seek", L"Go to time", L"ctrl+t" },
    { L"Playlist", L"Next", L"n" }, { L"Playlist", L"Previous", L"p" },
    { L"Speed", L"Faster", L"]" }, { L"Speed", L"Slower", L"[" }, { L"Speed", L"Normal speed", L"=" },
    { L"Tracks", L"Next subtitle", L"v" }, { L"Tracks", L"Next audio track", L"b" },
};

const Raw kSpotify[] = {
    { L"Playback", L"Play / pause", L"space" }, { L"Playback", L"Next track", L"ctrl+right" }, { L"Playback", L"Previous track", L"ctrl+left" },
    { L"Playback", L"Volume up", L"ctrl+up" }, { L"Playback", L"Volume down", L"ctrl+down" },
    { L"Go", L"Back", L"alt+left" }, { L"Go", L"Forward", L"alt+right" },
};

const Raw kDiscord[] = {
    { L"Voice", L"Mute", L"ctrl+shift+m" }, { L"Voice", L"Deafen", L"ctrl+shift+d" },
    { L"Go", L"Quick switcher", L"ctrl+k" }, { L"Go", L"Previous channel", L"alt+up" }, { L"Go", L"Next channel", L"alt+down" },
    { L"Go", L"Previous server", L"ctrl+alt+up" }, { L"Go", L"Next server", L"ctrl+alt+down" }, { L"Chat", L"Mark channel read", L"esc" },
    { L"Chat", L"Emoji", L"ctrl+e" },
};

const Raw kTeams[] = {
    { L"Calls", L"Mute", L"ctrl+shift+m" }, { L"Calls", L"Camera on / off", L"ctrl+shift+o" }, { L"Calls", L"Raise hand", L"ctrl+shift+k" },
    { L"Calls", L"Share screen", L"ctrl+shift+e" },
    { L"Go", L"Search", L"ctrl+e" }, { L"Go", L"New chat", L"ctrl+n" }, { L"Go", L"Activity", L"ctrl+1" }, { L"Go", L"Chat", L"ctrl+2" },
    { L"Go", L"Teams", L"ctrl+3" }, { L"Go", L"Calendar", L"ctrl+4" },
};

const Raw kZoom[] = {
    { L"Meeting", L"Mute", L"alt+a" }, { L"Meeting", L"Video on / off", L"alt+v" }, { L"Meeting", L"Share screen", L"alt+s" },
    { L"Meeting", L"Raise hand", L"alt+y" }, { L"Meeting", L"Chat", L"alt+h" }, { L"Meeting", L"Participants", L"alt+u" },
    { L"Meeting", L"Full screen", L"alt+f" }, { L"Meeting", L"Record", L"alt+r" },
};

const Raw kTerminal[] = {
    { L"Tabs", L"New tab", L"ctrl+shift+t" }, { L"Tabs", L"Next tab", L"ctrl+tab" }, { L"Tabs", L"Previous tab", L"ctrl+shift+tab" },
    { L"Panes", L"Split pane", L"alt+shift+d" }, { L"General", L"Command palette", L"ctrl+shift+p" }, { L"General", L"Settings", L"ctrl+," },
    { L"General", L"Find", L"ctrl+shift+f" }, { L"General", L"Full screen", L"f11" }, { L"General", L"Zoom in", L"ctrl+=" }, { L"General", L"Zoom out", L"ctrl+-" },
    { L"General", L"Scroll up", L"ctrl+shift+up" }, { L"General", L"Scroll down", L"ctrl+shift+down" },
};

const Raw kNotepad[] = {
    { L"File", L"New tab", L"ctrl+t" }, { L"File", L"Save", L"ctrl+s" }, { L"Edit", L"Find", L"ctrl+f" }, { L"Edit", L"Replace", L"ctrl+h" },
    { L"Edit", L"Go to line", L"ctrl+g" }, { L"Edit", L"Time and date", L"f5" }, { L"Edit", L"Undo", L"ctrl+z" },
    { L"View", L"Zoom in", L"ctrl+=" }, { L"View", L"Zoom out", L"ctrl+-" },
};

const Raw kFigma[] = {
    { L"Tools", L"Move", L"v" }, { L"Tools", L"Frame", L"f" }, { L"Tools", L"Rectangle", L"r" }, { L"Tools", L"Ellipse", L"o" }, { L"Tools", L"Line", L"l" },
    { L"Tools", L"Pen", L"p" }, { L"Tools", L"Text", L"t" }, { L"Tools", L"Scale", L"k" }, { L"Tools", L"Colour picker", L"i" },
    { L"Arrange", L"Group", L"ctrl+g" }, { L"Arrange", L"Auto layout", L"shift+a" }, { L"Arrange", L"Duplicate", L"ctrl+d" }, { L"Arrange", L"Create component", L"ctrl+alt+k" },
    { L"View", L"Zoom to fit", L"shift+1" }, { L"View", L"Zoom to selection", L"shift+2" }, { L"View", L"Zoom to 100%", L"shift+0" },
    { L"View", L"Show / hide UI", L"ctrl+\\" }, { L"General", L"Quick actions", L"ctrl+/" },
};

#define APP(title, exes, list) RawApp{ title, exes, list, sizeof(list) / sizeof(list[0]) }
const RawApp kApps[] = {
    APP(L"DaVinci Resolve", L"resolve", kResolve),
    APP(L"Adobe Premiere Pro", L"adobe premiere pro", kPremiere),
    APP(L"Adobe After Effects", L"afterfx", kAfterEffects),
    APP(L"Adobe Photoshop", L"photoshop", kPhotoshop),
    APP(L"Blender", L"blender", kBlender),
    APP(L"Visual Studio Code", L"code", kVsCode),
    APP(L"Google Chrome", L"chrome", kBrowser),
    APP(L"Microsoft Edge", L"msedge", kBrowser),
    APP(L"Firefox", L"firefox", kBrowser),
    APP(L"Brave", L"brave", kBrowser),
    APP(L"Opera", L"opera", kBrowser),
    APP(L"Vivaldi", L"vivaldi", kBrowser),
    APP(L"File Explorer", L"explorer", kExplorer),
    APP(L"Microsoft Word", L"winword", kWord),
    APP(L"Microsoft Excel", L"excel", kExcel),
    APP(L"Microsoft PowerPoint", L"powerpnt", kPowerPoint),
    APP(L"VLC", L"vlc", kVlc),
    APP(L"Spotify", L"spotify", kSpotify),
    APP(L"Discord", L"discord", kDiscord),
    APP(L"Microsoft Teams", L"ms-teams,teams", kTeams),
    APP(L"Zoom", L"zoom", kZoom),
    APP(L"Windows Terminal", L"windowsterminal", kTerminal),
    APP(L"Notepad", L"notepad", kNotepad),
    APP(L"Figma", L"figma", kFigma),
};
#undef APP

std::vector<std::wstring> SplitExes(const wchar_t* exes) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (const wchar_t* p = exes; ; ++p) {
        if (*p == L',' || *p == 0) { if (!cur.empty()) out.push_back(cur); cur.clear(); if (!*p) break; }
        else cur += *p;
    }
    return out;
}

const RawApp* FindApp(const std::wstring& exe) {
    for (const auto& a : kApps)
        for (const auto& e : SplitExes(a.exes)) if (e == exe) return &a;
    return nullptr;
}

void Append(std::vector<Shortcut>& out, const Raw* list, size_t count) {
    for (size_t i = 0; i < count; ++i) out.push_back({ list[i].group, list[i].name, list[i].keys });
}

bool IsOffice(const std::wstring& exe) { return exe == L"winword" || exe == L"excel" || exe == L"powerpnt"; }

} // namespace

std::vector<App> KnownApps() {
    std::vector<App> out;
    for (const auto& a : kApps) out.push_back({ a.title, SplitExes(a.exes) });
    return out;
}

App KnownApp(const std::wstring& exe) {
    if (const RawApp* a = FindApp(exe)) return { a->title, SplitExes(a->exes) };
    return {};
}

std::vector<Shortcut> BuiltIn(const std::wstring& exe) {
    std::vector<Shortcut> out;
    const RawApp* a = FindApp(exe);
    if (!a) return out;
    Append(out, a->list, a->count);
    if (IsOffice(exe)) Merge(out, [] { std::vector<Shortcut> o; Append(o, kOffice, sizeof(kOffice) / sizeof(kOffice[0])); return o; }());
    return out;
}

// ---- Qt key codes (DaVinci Resolve and other Qt apps) ------------------------------------------------

std::wstring QtKeyToChord(uint32_t key) {
    constexpr uint32_t kShift = 0x02000000, kCtrl = 0x04000000, kAlt = 0x08000000, kMeta = 0x10000000, kKeypad = 0x20000000;
    const uint32_t mods = key & 0xFE000000u;
    const uint32_t k = key & 0x01FFFFFFu;
    if (k == 0) return {};
    std::wstring name;
    const bool keypad = (mods & kKeypad) != 0;
    if (k >= 0x01000030 && k <= 0x01000047) name = L"f" + std::to_wstring(k - 0x01000030 + 1);   // F1..F24
    else if (k >= 0x01000000) {
        switch (k) {
            case 0x01000000: name = L"esc"; break;
            case 0x01000001: name = L"tab"; break;
            case 0x01000003: name = L"backspace"; break;
            case 0x01000004: case 0x01000005: name = L"enter"; break;
            case 0x01000006: name = L"insert"; break;
            case 0x01000007: name = L"delete"; break;
            case 0x01000010: name = L"home"; break;
            case 0x01000011: name = L"end"; break;
            case 0x01000012: name = L"left"; break;
            case 0x01000013: name = L"up"; break;
            case 0x01000014: name = L"right"; break;
            case 0x01000015: name = L"down"; break;
            case 0x01000016: name = L"pageup"; break;
            case 0x01000017: name = L"pagedown"; break;
            default: return {};
        }
    } else if (k >= L'A' && k <= L'Z') {
        name = std::wstring(1, static_cast<wchar_t>(L'a' + (k - L'A')));
    } else if (k >= L'0' && k <= L'9') {
        name = keypad ? L"num" + std::wstring(1, static_cast<wchar_t>(k)) : std::wstring(1, static_cast<wchar_t>(k));
    } else if (k == 0x20) {
        name = L"space";
    } else if (keypad && (k == L'+' || k == L'-' || k == L'*' || k == L'/' || k == L'.')) {
        name = k == L'+' ? L"numplus" : k == L'-' ? L"numminus" : k == L'*' ? L"numstar" : k == L'/' ? L"numslash" : L"numdot";
    } else {
        switch (k) {
            case L'=': case L'-': case L',': case L'.': case L'/': case L'\\': case L'[': case L']': case L';': case L'\'': case L'`':
                name = std::wstring(1, static_cast<wchar_t>(k));
                break;
            case L'+': return std::wstring(mods & kCtrl ? L"ctrl+" : L"") + (mods & kAlt ? L"alt+" : L"") + L"shift+=";   // + is shift and =
            default: return {};   // other shifted symbols: the layout decides which key they are
        }
    }
    std::wstring out;
    if (mods & kCtrl) out += L"ctrl+";
    if (mods & kAlt) out += L"alt+";
    if (mods & kShift) out += L"shift+";
    if (mods & kMeta) out += L"win+";
    return out + name;
}

// ---- DaVinci Resolve's keyboard preset ----------------------------------------------------------------

namespace {

std::wstring Words(const std::wstring& camel) {
    // "MulticamCutToAngle3" -> "Multicam cut to angle 3"; "TrackLockToggleA1" -> "Track lock toggle A1"
    std::vector<std::wstring> words;
    size_t i = 0;
    while (i < camel.size()) {
        const wchar_t c = camel[i];
        if (c == L'_' || c == L' ' || c == L'.') { ++i; continue; }
        std::wstring w;
        if (std::iswupper(c) && i + 1 < camel.size() && std::iswdigit(camel[i + 1])) {   // A1, V6
            w += c;
            ++i;
            while (i < camel.size() && std::iswdigit(camel[i])) w += camel[i++];
        } else if (std::iswdigit(c)) {
            while (i < camel.size() && std::iswdigit(camel[i])) w += camel[i++];
        } else if (std::iswupper(c) && i + 1 < camel.size() && std::iswupper(camel[i + 1])) {   // XML, LUT
            while (i < camel.size() && std::iswupper(camel[i]) && !(i + 1 < camel.size() && std::iswlower(camel[i + 1]))) w += camel[i++];
            if (w.empty()) w += camel[i++];
        } else {
            w += camel[i++];
            while (i < camel.size() && std::iswlower(camel[i])) w += camel[i++];
        }
        if (!w.empty()) words.push_back(w);
    }
    std::wstring out;
    for (size_t n = 0; n < words.size(); ++n) {
        std::wstring w = words[n];
        const bool caps = w.size() > 1 && std::all_of(w.begin(), w.end(), [](wchar_t ch) { return std::iswupper(ch) || std::iswdigit(ch); });
        if (!caps) {
            for (auto& ch : w) ch = static_cast<wchar_t>(std::towlower(ch));
            if (n == 0) w[0] = static_cast<wchar_t>(std::towupper(w[0]));
        }
        if (!out.empty()) out += L' ';
        out += w;
    }
    return out;
}

struct Prefix { const wchar_t* id; const wchar_t* group; };
const Prefix kGroups[] = {
    { L"control", L"Playback" }, { L"edit", L"Edit" }, { L"trim", L"Trim" }, { L"mark", L"Mark" }, { L"timeline", L"Timeline" },
    { L"clip", L"Clip" }, { L"view", L"View" }, { L"file", L"File" }, { L"workspace", L"Workspace" }, { L"session", L"Color" },
    { L"nodes", L"Color nodes" }, { L"fairlight", L"Fairlight" }, { L"gang", L"Fairlight" }, { L"resolve", L"DaVinci Resolve" }, { L"help", L"Help" },
};
const wchar_t* const kGroupOrder[] = { L"Playback", L"Edit", L"Trim", L"Mark", L"Timeline", L"Clip", L"View", L"File", L"Workspace",
                                       L"Color", L"Color nodes", L"Fairlight", L"Fusion", L"Media pool", L"DaVinci Resolve", L"Help" };

int GroupRank(const std::wstring& g) {
    for (int i = 0; i < static_cast<int>(std::size(kGroupOrder)); ++i) if (g == kGroupOrder[i]) return i;
    return 99;
}

// Big-endian reader over the preset's hex blob (Qt's QDataStream)
struct Reader {
    const std::vector<uint8_t>& d;
    size_t pos = 0;
    bool ok = true;
    uint32_t U32() {
        if (pos + 4 > d.size()) { ok = false; return 0; }
        const uint32_t v = (uint32_t(d[pos]) << 24) | (uint32_t(d[pos + 1]) << 16) | (uint32_t(d[pos + 2]) << 8) | d[pos + 3];
        pos += 4;
        return v;
    }
    std::wstring Str() {
        const uint32_t n = U32();
        if (!ok || n == 0xFFFFFFFFu) return {};
        if (n % 2 || pos + n > d.size() || n > 4096) { ok = false; return {}; }
        std::wstring s;
        for (uint32_t i = 0; i < n; i += 2) s += static_cast<wchar_t>((d[pos + i] << 8) | d[pos + i + 1]);
        pos += n;
        return s;
    }
};

} // namespace

void NameResolveCommand(const std::wstring& id, std::wstring& group, std::wstring& name) {
    std::wstring rest = id;
    group.clear();
    const size_t dots = id.find(L"..");
    if (dots != std::wstring::npos) {
        const std::wstring scope = id.substr(0, dots);
        rest = id.substr(dots + 2);
        if (scope.rfind(L"Fusion", 0) == 0) {
            group = L"Fusion";
            // "fuHotkey_FlowView_Flow_Go_To_Bookmark { index = 9 }": drop the prefix and the view's class name
            std::wstring index;
            if (const size_t brace = rest.find(L'{'); brace != std::wstring::npos) {
                for (wchar_t c : rest.substr(brace)) if (std::iswdigit(c)) index += c;
                rest = rest.substr(0, brace);
            }
            if (rest.rfind(L"fuHotkey_", 0) == 0) rest = rest.substr(9);
            if (const size_t u = rest.find(L'_'); u != std::wstring::npos) rest = rest.substr(u + 1);
            name = Words(rest) + (index.empty() ? L"" : L" " + index);
            return;
        }
        if (scope.rfind(L"Fairlight", 0) == 0) group = L"Fairlight";
        else if (scope == L"MediaPool") group = L"Media pool";
    }
    size_t lower = 0;
    while (lower < rest.size() && std::iswlower(rest[lower])) ++lower;
    const std::wstring prefix = rest.substr(0, lower);
    for (const auto& p : kGroups) {
        if (prefix == p.id) {
            if (group.empty()) group = p.group;
            rest = rest.substr(lower);
            break;
        }
    }
    if (group.empty()) group = L"Other";
    name = Words(rest);
}

std::vector<Shortcut> ParseResolvePreset(const std::string& xml) {
    std::vector<Shortcut> out;
    const size_t open = xml.find("<PresetListBA>");
    if (open == std::string::npos) return out;
    const size_t start = open + 14, end = xml.find("</PresetListBA>", start);
    if (end == std::string::npos || (end - start) % 2) return out;
    std::vector<uint8_t> bytes;
    bytes.reserve((end - start) / 2);
    auto hex = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    for (size_t i = start; i < end; i += 2) {
        const int hi = hex(xml[i]), lo = hex(xml[i + 1]);
        if (hi < 0 || lo < 0) return out;
        bytes.push_back(static_cast<uint8_t>(hi * 16 + lo));
    }
    // presets: count, then per preset (the first is the one in use): an id, its name, a version, and the commands
    Reader r{ bytes };
    const uint32_t presets = r.U32();
    if (!r.ok || presets == 0) return out;
    r.U32();         // the preset's number
    r.Str();         // its name ("DaVinci Resolve")
    r.U32();         // a version
    r.U32();         // a flag
    const uint32_t count = r.U32();
    if (!r.ok || count > 5000) return out;
    std::set<std::wstring> seen;
    for (uint32_t i = 0; i < count && r.ok; ++i) {
        const std::wstring id = r.Str();
        const uint32_t seqs = r.U32();
        if (!r.ok || seqs > 16) break;
        std::wstring keys;
        for (uint32_t s = 0; s < seqs && r.ok; ++s) {
            const uint32_t n = r.U32();
            if (n > 4) { r.ok = false; break; }
            uint32_t first = 0;
            for (uint32_t k = 0; k < n; ++k) { const uint32_t v = r.U32(); if (k == 0) first = v; }
            if (keys.empty() && n == 1) keys = QtKeyToChord(first);   // the first single-key sequence Wincast can press
        }
        if (keys.empty() || id.empty()) continue;
        Shortcut sc;
        NameResolveCommand(id, sc.group, sc.name);
        sc.keys = keys;
        if (sc.name.empty() || !seen.insert(sc.group + L"|" + sc.name + L"|" + keys).second) continue;
        out.push_back(std::move(sc));
    }
    std::stable_sort(out.begin(), out.end(), [](const Shortcut& a, const Shortcut& b) {
        const int ra = GroupRank(a.group), rb = GroupRank(b.group);
        if (ra != rb) return ra < rb;
        if (a.group != b.group) return a.group < b.group;
        return a.name < b.name;
    });
    return out;
}

void Merge(std::vector<Shortcut>& list, const std::vector<Shortcut>& more) {
    std::set<std::wstring> keys;
    for (const auto& s : list) keys.insert(s.keys);
    for (const auto& s : more) if (!s.keys.empty() && keys.insert(s.keys).second) list.push_back(s);
}

std::vector<Shortcut> ForApp(const std::wstring& exe, std::wstring* source) {
    std::vector<Shortcut> out;
    if (source) source->clear();
    if (exe == L"resolve") {
        wchar_t* roaming = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)) && roaming) {
            const std::wstring path = std::wstring(roaming) + L"\\Blackmagic Design\\DaVinci Resolve\\Preferences\\keyboard.preset.xml";
            CoTaskMemFree(roaming);
            std::ifstream f(path, std::ios::binary);
            if (f) {
                std::stringstream ss;
                ss << f.rdbuf();
                out = ParseResolvePreset(ss.str());
                if (!out.empty() && source) *source = L"your Resolve keyboard settings";
            }
        }
    }
    if (out.empty()) {
        out = BuiltIn(exe);
        if (!out.empty() && source) *source = L"Wincast's list of the default keys";
    }
    return out;
}

} // namespace Wincast::Engine::AppShortcuts
