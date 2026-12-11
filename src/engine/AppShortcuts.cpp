#include "engine/AppShortcuts.h"
#include "hotkey/HotkeyRules.h"
#include "utils/JsonUtil.h"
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

struct Raw { const wchar_t* group; const wchar_t* name; const wchar_t* keys; const wchar_t* context = L""; const wchar_t* command = L""; };
struct RawApp { const wchar_t* title; const wchar_t* exes; const Raw* list; size_t count; };

// Default shortcuts (Windows) of popular apps. Only keys that are the app's documented defaults (checked entry by entry
// against the vendors' pages, 8 Dec 2026); nothing that closes, quits, deletes, unsends or blocks on its own.

const Raw kBrowser[] = {   // Chrome, Edge and Firefox agree on all of these
    { L"Tabs", L"New tab", L"ctrl+t" }, { L"Tabs", L"Reopen closed tab", L"ctrl+shift+t" }, { L"Tabs", L"Next tab", L"ctrl+pagedown" },
    { L"Tabs", L"Previous tab", L"ctrl+pageup" }, { L"Tabs", L"First tab", L"ctrl+1" }, { L"Tabs", L"Last tab", L"ctrl+9" }, { L"Tabs", L"New window", L"ctrl+n" },
    { L"Page", L"Back", L"alt+left" }, { L"Page", L"Forward", L"alt+right" }, { L"Page", L"Reload", L"f5" }, { L"Page", L"Reload, skip the cache", L"ctrl+shift+r" },
    { L"Page", L"Find on page", L"ctrl+f" }, { L"Page", L"Find next", L"f3" }, { L"Page", L"Zoom in", L"ctrl+=" }, { L"Page", L"Zoom out", L"ctrl+-" },
    { L"Page", L"Reset zoom", L"ctrl+0" }, { L"Page", L"Full screen", L"f11" }, { L"Page", L"Print", L"ctrl+p" }, { L"Page", L"Top of the page", L"home" },
    { L"Page", L"Bottom of the page", L"end" },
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
    { L"Playback", L"Previous keyframe", L"[", L"Inspector" }, { L"Playback", L"Next keyframe", L"]", L"Inspector" },
    { L"Playback", L"Previous keyframe", L"shift+;", L"Timeline" }, { L"Playback", L"Next keyframe", L"shift+'", L"Timeline" },
    { L"Mark", L"Mark in", L"i" }, { L"Mark", L"Mark out", L"o" }, { L"Mark", L"Add marker", L"m" }, { L"Mark", L"Add flag", L"g" },
    { L"Edit", L"Selection mode", L"a" }, { L"Edit", L"Blade edit mode", L"b" }, { L"Edit", L"Trim edit mode", L"t" }, { L"Edit", L"Dynamic trim mode", L"w" },
    { L"Edit", L"Razor (split at the playhead)", L"ctrl+b" }, { L"Edit", L"Ripple cut", L"ctrl+shift+x" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" },
    { L"Edit", L"Snapping", L"n" }, { L"Edit", L"Linked selection", L"ctrl+shift+l" }, { L"Edit", L"Match frame", L"f" },
    { L"Edit", L"Add transition", L"ctrl+t" }, { L"Edit", L"Add video transition", L"alt+t" }, { L"Edit", L"Add audio transition", L"shift+t" },
    { L"Edit", L"Insert", L"f9" }, { L"Edit", L"Overwrite", L"f10" }, { L"Edit", L"Replace", L"f11" }, { L"Edit", L"Place on top", L"f12" }, { L"Edit", L"Append at end", L"shift+f12" },
    { L"Edit", L"Ripple overwrite", L"shift+f10" }, { L"Edit", L"Fit to fill", L"shift+f11" },
    { L"Clip", L"Retime controls", L"ctrl+r" }, { L"Clip", L"Freeze frame", L"shift+r" },
    { L"View", L"Zoom in", L"ctrl+=" }, { L"View", L"Zoom out", L"ctrl+-" }, { L"View", L"Zoom to fit", L"shift+z" },
    { L"File", L"Save project", L"ctrl+s" }, { L"File", L"Import media", L"ctrl+i" },
};

const Raw kPremiere[] = {
    { L"Playback", L"Play / stop", L"space" }, { L"Playback", L"Play reverse", L"j" }, { L"Playback", L"Stop", L"k" }, { L"Playback", L"Play forward", L"l" },
    { L"Playback", L"Previous edit point", L"up" }, { L"Playback", L"Next edit point", L"down" },
    { L"Playback", L"Go to in", L"shift+i" }, { L"Playback", L"Go to out", L"shift+o" },
    { L"Mark", L"Mark in", L"i" }, { L"Mark", L"Mark out", L"o" }, { L"Mark", L"Mark clip", L"x" }, { L"Mark", L"Add marker", L"m" },
    { L"Tools", L"Selection tool", L"v" }, { L"Tools", L"Razor tool", L"c" }, { L"Tools", L"Ripple edit tool", L"b" }, { L"Tools", L"Rolling edit tool", L"n" },
    { L"Tools", L"Rate stretch tool", L"r" }, { L"Tools", L"Slip tool", L"y" }, { L"Tools", L"Slide tool", L"u" }, { L"Tools", L"Pen tool", L"p" },
    { L"Tools", L"Hand tool", L"h" }, { L"Tools", L"Track select forward", L"a" },
    { L"Edit", L"Add edit", L"ctrl+k" }, { L"Edit", L"Add edit to all tracks", L"ctrl+shift+k" }, { L"Edit", L"Extend edit to the playhead", L"e" },
    { L"Edit", L"Ripple trim previous to playhead", L"q" },
    { L"Edit", L"Ripple trim next to playhead", L"w" }, { L"Edit", L"Default video transition", L"ctrl+d" }, { L"Edit", L"Default audio transition", L"ctrl+shift+d" },
    { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" }, { L"Edit", L"Snap", L"s" },
    { L"View", L"Zoom in", L"=" }, { L"View", L"Zoom out", L"-" }, { L"View", L"Zoom to sequence", L"\\" }, { L"View", L"Maximize panel", L"`" },
    { L"File", L"Save", L"ctrl+s" }, { L"File", L"Export media", L"ctrl+m" }, { L"File", L"Import", L"ctrl+i" },
};

const Raw kAfterEffects[] = {
    { L"Playback", L"Preview", L"space" }, { L"Playback", L"Previous frame", L"pageup" }, { L"Playback", L"Next frame", L"pagedown" },
    { L"Playback", L"Start of the comp", L"home" }, { L"Playback", L"End of the comp", L"end" },
    { L"Playback", L"Previous keyframe", L"j" }, { L"Playback", L"Next keyframe", L"k" },
    { L"Playback", L"Set work area start to the playhead", L"b" }, { L"Playback", L"Set work area end to the playhead", L"n" },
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
    { L"Object", L"Add", L"shift+a" }, { L"Object", L"Duplicate", L"shift+d" }, { L"Object", L"Join", L"ctrl+j", L"Object mode" }, { L"Object", L"Hide", L"h" },
    { L"Object", L"Show hidden", L"alt+h" }, { L"Object", L"Select all", L"a" }, { L"Object", L"Deselect all", L"alt+a" },
    { L"Mesh", L"Extrude", L"e", L"Edit mode" }, { L"Mesh", L"Loop cut", L"ctrl+r", L"Edit mode" }, { L"Mesh", L"Inset", L"i", L"Edit mode" },
    { L"Animation", L"Insert keyframe", L"i", L"Object mode" }, { L"Animation", L"Play animation", L"space" }, { L"Animation", L"Previous frame", L"left" },
    { L"Animation", L"Next frame", L"right" }, { L"Animation", L"Start frame", L"shift+left" }, { L"Animation", L"End frame", L"shift+right" },
    { L"View", L"View pie menu", L"`" }, { L"View", L"Shading pie menu", L"z" }, { L"View", L"Sidebar", L"n" }, { L"View", L"Toolbar", L"t" },
    { L"View", L"Maximize area", L"ctrl+space" }, { L"View", L"Camera view", L"num0" }, { L"View", L"Front view", L"num1" }, { L"View", L"Right view", L"num3" },
    { L"View", L"Top view", L"num7" }, { L"View", L"Frame selected", L"numdot" },
    { L"General", L"Menu search", L"f3" }, { L"General", L"Rename the active item", L"f2" }, { L"General", L"Adjust last operation", L"f9" },
    { L"File", L"Render image", L"f12" }, { L"File", L"Save", L"ctrl+s" }, { L"Edit", L"Undo", L"ctrl+z" }, { L"Edit", L"Redo", L"ctrl+shift+z" },
};

// VS Code and the editors built on it (Cursor, Windsurf, Antigravity, VSCodium): command ids let your keybindings.json win
const Raw kVsCode[] = {
    { L"General", L"Command palette", L"ctrl+shift+p", L"", L"workbench.action.showCommands" },
    { L"General", L"Quick open a file", L"ctrl+p", L"", L"workbench.action.quickOpen" },
    { L"General", L"Settings", L"ctrl+,", L"", L"workbench.action.openSettings" },
    { L"View", L"Side bar", L"ctrl+b", L"", L"workbench.action.toggleSidebarVisibility" },
    { L"View", L"Terminal", L"ctrl+`", L"", L"workbench.action.terminal.toggleTerminal" },
    { L"View", L"Explorer", L"ctrl+shift+e", L"", L"workbench.view.explorer" },
    { L"View", L"Search in files", L"ctrl+shift+f", L"", L"workbench.action.findInFiles" },
    { L"View", L"Source control", L"ctrl+shift+g", L"", L"workbench.view.scm" },
    { L"View", L"Extensions", L"ctrl+shift+x", L"", L"workbench.view.extensions" },
    { L"View", L"Zoom in", L"ctrl+=", L"", L"workbench.action.zoomIn" },
    { L"View", L"Zoom out", L"ctrl+-", L"", L"workbench.action.zoomOut" },
    { L"Editor", L"Next editor tab", L"ctrl+pagedown", L"", L"workbench.action.nextEditor" },
    { L"Editor", L"Previous editor tab", L"ctrl+pageup", L"", L"workbench.action.previousEditor" },
    { L"Editor", L"Split editor", L"ctrl+\\", L"", L"workbench.action.splitEditor" },
    { L"Edit", L"Find", L"ctrl+f", L"", L"actions.find" },
    { L"Edit", L"Replace", L"ctrl+h", L"", L"editor.action.startFindReplaceAction" },
    { L"Edit", L"Go to line", L"ctrl+g", L"", L"workbench.action.gotoLine" },
    { L"Edit", L"Toggle comment", L"ctrl+/", L"", L"editor.action.commentLine" },
    { L"Edit", L"Format document", L"shift+alt+f", L"", L"editor.action.formatDocument" },
    { L"Edit", L"Move line up", L"alt+up", L"", L"editor.action.moveLinesUpAction" },
    { L"Edit", L"Move line down", L"alt+down", L"", L"editor.action.moveLinesDownAction" },
    { L"Edit", L"Copy line down", L"shift+alt+down", L"", L"editor.action.copyLinesDownAction" },
    { L"Edit", L"Select next match", L"ctrl+d", L"", L"editor.action.addSelectionToNextFindMatch" },
    { L"Edit", L"Undo", L"ctrl+z", L"", L"undo" },
    { L"Edit", L"Redo", L"ctrl+y", L"", L"redo" },
    { L"Code", L"Go to definition", L"f12", L"", L"editor.action.revealDefinition" },
    { L"Code", L"Rename symbol", L"f2", L"", L"editor.action.rename" },
    { L"Code", L"Run / debug", L"f5", L"", L"workbench.action.debug.start" },
    { L"File", L"Save", L"ctrl+s", L"", L"workbench.action.files.save" },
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
const Raw kPowerPoint[] = {   // no Ctrl+D: Microsoft lists it as Duplicate and as Close
    { L"Show", L"Start the slide show", L"f5" }, { L"Show", L"From this slide", L"shift+f5" }, { L"Slides", L"New slide", L"ctrl+m" },
    { L"Format", L"Centre", L"ctrl+e" }, { L"Format", L"Group", L"ctrl+g" }, { L"Insert", L"Link", L"ctrl+k" },
};

const Raw kVlc[] = {
    { L"Playback", L"Play / pause", L"space" }, { L"Playback", L"Full screen", L"f" }, { L"Playback", L"Mute", L"m" },
    { L"Playback", L"Volume up", L"ctrl+up" }, { L"Playback", L"Volume down", L"ctrl+down" },
    { L"Seek", L"Back 3 s", L"shift+left" }, { L"Seek", L"Forward 3 s", L"shift+right" }, { L"Seek", L"Back 10 s", L"alt+left" }, { L"Seek", L"Forward 10 s", L"alt+right" },
    { L"Seek", L"Next frame", L"e" }, { L"Seek", L"Go to time", L"ctrl+t" },
    { L"Playlist", L"Next", L"n" }, { L"Playlist", L"Previous", L"p" },
    { L"Speed", L"Faster", L"numplus" }, { L"Speed", L"Slower", L"numminus" },
    { L"Speed", L"Faster (fine step)", L"]" }, { L"Speed", L"Slower (fine step)", L"[" }, { L"Speed", L"Normal speed", L"=" },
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

const Raw kTeams[] = {   // Ctrl+1-4 open the apps on Teams' app bar in their order, which you can change
    { L"Calls", L"Mute", L"ctrl+shift+m" }, { L"Calls", L"Camera on / off", L"ctrl+shift+o" }, { L"Calls", L"Raise hand", L"ctrl+shift+k" },
    { L"Calls", L"Share screen", L"ctrl+shift+e" },
    { L"Go", L"Search", L"ctrl+e" }, { L"Go", L"New chat", L"ctrl+n" }, { L"Go", L"1st app on the app bar (Activity)", L"ctrl+1" },
    { L"Go", L"2nd app on the app bar (Chat)", L"ctrl+2" }, { L"Go", L"3rd app on the app bar", L"ctrl+3" }, { L"Go", L"4th app on the app bar", L"ctrl+4" },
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
    { L"View", L"Show / hide UI", L"ctrl+\\" }, { L"General", L"Quick actions", L"ctrl+k" },
};

// WhatsApp's Help Center, Windows tab (faq.whatsapp.com/6204576529560565). Left out: block, forward, lock, voice
// recording, close chat.
const Raw kWhatsApp[] = {
    { L"Chats", L"New chat", L"ctrl+alt+n" }, { L"Chats", L"New group", L"ctrl+shift+n" }, { L"Chats", L"Search", L"ctrl+alt+/" },
    { L"Chats", L"Search in this chat", L"ctrl+shift+f" }, { L"Chats", L"Extended search", L"alt+k" },
    { L"Chats", L"Next chat", L"ctrl+]" }, { L"Chats", L"Previous chat", L"ctrl+[" },
    { L"Chats", L"Chat 1 (top of the list)", L"ctrl+1" }, { L"Chats", L"Chat 2", L"ctrl+2" }, { L"Chats", L"Chat 3", L"ctrl+3" }, { L"Chats", L"Chat 4", L"ctrl+4" },
    { L"Chats", L"Chat 5", L"ctrl+5" }, { L"Chats", L"Chat 6", L"ctrl+6" }, { L"Chats", L"Chat 7", L"ctrl+7" }, { L"Chats", L"Chat 8", L"ctrl+8" },
    { L"Chats", L"Chat 9", L"ctrl+9" },
    { L"Chat", L"Mark as unread", L"ctrl+shift+u" }, { L"Chat", L"Mute", L"ctrl+shift+m" }, { L"Chat", L"Archive chat", L"ctrl+shift+a" },
    { L"Chat", L"Pin chat", L"ctrl+alt+shift+p" }, { L"Chat", L"Chat info", L"alt+i" },
    { L"Messages", L"Reply", L"alt+r" }, { L"Messages", L"Reply privately", L"ctrl+alt+r" }, { L"Messages", L"Star message", L"alt+8" },
    { L"Messages", L"Edit last message", L"ctrl+up" }, { L"Messages", L"Attach", L"alt+a" },
    { L"Messages", L"Emoji panel", L"ctrl+alt+e" }, { L"Messages", L"GIF panel", L"ctrl+alt+g" }, { L"Messages", L"Sticker panel", L"ctrl+alt+s" },
    { L"General", L"Profile and about", L"ctrl+alt+p" }, { L"General", L"Settings", L"alt+s" },
    { L"General", L"Zoom in", L"ctrl+=" }, { L"General", L"Zoom out", L"ctrl+-" }, { L"General", L"Reset zoom", L"ctrl+0" },
};

// Slack's help page (slack.com/help/articles/201374536). Left out: Ctrl+Z (unsends a message), Delete, close, quit, huddles.
const Raw kSlack[] = {
    { L"Go", L"Jump to a conversation", L"ctrl+k" }, { L"Go", L"Search", L"ctrl+g" }, { L"Go", L"Search in this conversation", L"ctrl+f" },
    { L"Go", L"Back", L"alt+left" }, { L"Go", L"Forward", L"alt+right" },
    { L"Go", L"Previous channel or DM", L"alt+up" }, { L"Go", L"Next channel or DM", L"alt+down" },
    { L"Go", L"Previous unread channel or DM", L"alt+shift+up" }, { L"Go", L"Next unread channel or DM", L"alt+shift+down" },
    { L"Go", L"Most recent unread message", L"ctrl+j" },
    { L"Views", L"Home", L"ctrl+shift+1" }, { L"Views", L"DMs", L"ctrl+shift+2" }, { L"Views", L"Activity", L"ctrl+shift+m" },
    { L"Views", L"Threads", L"ctrl+shift+t" }, { L"Views", L"All unreads", L"ctrl+shift+a" }, { L"Views", L"Browse channels", L"ctrl+shift+l" },
    { L"Views", L"People", L"ctrl+shift+e" }, { L"Views", L"Conversation details", L"ctrl+shift+i" }, { L"Views", L"Hide the right sidebar", L"ctrl+." },
    { L"Messages", L"New message", L"ctrl+n" }, { L"Messages", L"Mark this conversation read", L"esc" }, { L"Messages", L"Mark all read", L"shift+esc" },
    { L"Messages", L"Set your status", L"ctrl+shift+y" }, { L"Messages", L"Upload a file", L"ctrl+o" },
    { L"Format", L"Bold", L"ctrl+b" }, { L"Format", L"Italic", L"ctrl+i" }, { L"Format", L"Strikethrough", L"ctrl+shift+x" },
    { L"Format", L"Code", L"ctrl+shift+c" }, { L"Format", L"Bulleted list", L"ctrl+shift+8" }, { L"Format", L"Numbered list", L"ctrl+shift+7" },
    { L"General", L"Preferences", L"ctrl+," }, { L"General", L"Full screen", L"f11" }, { L"General", L"Previous workspace", L"ctrl+shift+tab" },
    { L"General", L"Next workspace", L"ctrl+tab" },
};

// Telegram Desktop's defaults (its source, core/shortcuts.cpp); command ids let your shortcuts-custom.json win.
// Left out: close, quit, lock, Ctrl+R (both "read chat" and "record voice") and Ctrl+1-8 (pinned chat or folder).
const Raw kTelegram[] = {
    { L"Chats", L"Search", L"ctrl+f", L"", L"search" }, { L"Chats", L"Next chat", L"ctrl+pagedown", L"", L"next_chat" },
    { L"Chats", L"Previous chat", L"ctrl+pageup", L"", L"previous_chat" }, { L"Chats", L"First chat", L"ctrl+alt+home", L"", L"first_chat" },
    { L"Chats", L"Last chat", L"ctrl+alt+end", L"", L"last_chat" }, { L"Chats", L"Saved messages", L"ctrl+0", L"", L"self_chat" },
    { L"Chats", L"Archive", L"ctrl+9", L"", L"show_archive" }, { L"Chats", L"Contacts", L"ctrl+j", L"", L"show_contacts" },
    { L"Folders", L"Next folder", L"ctrl+shift+down", L"", L"next_folder" }, { L"Folders", L"Previous folder", L"ctrl+shift+up", L"", L"previous_folder" },
    { L"Chat", L"Chat menu", L"ctrl+\\", L"", L"show_chat_menu" }, { L"Chat", L"Chat preview", L"ctrl+]", L"", L"show_chat_preview" },
    { L"General", L"Minimize", L"ctrl+m", L"", L"minimize_telegram" }, { L"General", L"Reopen closed window", L"ctrl+shift+t", L"", L"reopen_closed_window" },
};

#define APP(title, exes, list) RawApp{ title, exes, list, sizeof(list) / sizeof(list[0]) }
const RawApp kApps[] = {
    APP(L"DaVinci Resolve", L"resolve", kResolve),
    APP(L"Adobe Premiere Pro", L"adobe premiere pro", kPremiere),
    APP(L"Adobe After Effects", L"afterfx", kAfterEffects),
    APP(L"Adobe Photoshop", L"photoshop", kPhotoshop),
    APP(L"Blender", L"blender", kBlender),
    APP(L"Visual Studio Code", L"code,code - insiders", kVsCode),
    APP(L"Cursor", L"cursor", kVsCode),
    APP(L"Windsurf", L"windsurf", kVsCode),
    APP(L"Antigravity", L"antigravity", kVsCode),
    APP(L"VSCodium", L"vscodium,codium", kVsCode),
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
    APP(L"WhatsApp", L"whatsapp.root,whatsapp", kWhatsApp),
    APP(L"Slack", L"slack", kSlack),
    APP(L"Telegram", L"telegram", kTelegram),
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
    for (size_t i = 0; i < count; ++i) {
        Shortcut sc;
        sc.group = list[i].group;
        sc.name = list[i].name;
        sc.keys = CanonicalChord(list[i].keys);
        sc.context = list[i].context;
        sc.command = list[i].command;
        if (!sc.keys.empty()) out.push_back(std::move(sc));
    }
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

std::vector<std::wstring> UnreadableBuiltIns() {
    std::vector<std::wstring> out;
    auto check = [&](const wchar_t* title, const Raw* list, size_t count) {
        for (size_t i = 0; i < count; ++i)
            if (CanonicalChord(list[i].keys).empty()) out.push_back(std::wstring(title) + L": " + list[i].name + L" = " + list[i].keys);
    };
    for (const auto& a : kApps) check(a.title, a.list, a.count);
    check(L"Office", kOffice, sizeof(kOffice) / sizeof(kOffice[0]));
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
        std::vector<std::wstring> keys;   // every single-key sequence Wincast can press, in Resolve's order
        for (uint32_t s = 0; s < seqs && r.ok; ++s) {
            const uint32_t n = r.U32();
            if (n > 4) { r.ok = false; break; }
            uint32_t first = 0;
            for (uint32_t k = 0; k < n; ++k) { const uint32_t v = r.U32(); if (k == 0) first = v; }
            if (n != 1) continue;
            const std::wstring chord = CanonicalChord(QtKeyToChord(first));
            if (!chord.empty() && std::find(keys.begin(), keys.end(), chord) == keys.end()) keys.push_back(chord);
        }
        if (keys.empty() || id.empty()) continue;
        Shortcut sc;
        NameResolveCommand(id, sc.group, sc.name);
        sc.keys = keys.front();
        sc.moreKeys.assign(keys.begin() + 1, keys.end());
        sc.command = id;
        if (sc.group == L"Color" || sc.group == L"Color nodes") sc.context = L"Color page";
        else if (sc.group == L"Fairlight") sc.context = L"Fairlight page";
        else if (sc.group == L"Fusion") sc.context = L"Fusion page";
        if (sc.name.empty() || !seen.insert(sc.group + L"|" + sc.name + L"|" + sc.keys).second) continue;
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

// ---- One chord format, and the user's own bindings over the defaults ------------------------------------

namespace {

// The key as the built-in lists write it: punctuation as itself ("=", "["), the rest by name ("pagedown", "num4")
std::wstring KeyText(UINT vk) {
    if (vk >= 'A' && vk <= 'Z') return std::wstring(1, static_cast<wchar_t>(L'a' + (vk - 'A')));
    if (vk >= '0' && vk <= '9') return std::wstring(1, static_cast<wchar_t>(vk));
    switch (vk) {
        case VK_OEM_PLUS: return L"=";
        case VK_OEM_MINUS: return L"-";
        case VK_OEM_COMMA: return L",";
        case VK_OEM_PERIOD: return L".";
        case VK_OEM_2: return L"/";
        case VK_OEM_1: return L";";
        case VK_OEM_7: return L"'";
        case VK_OEM_4: return L"[";
        case VK_OEM_6: return L"]";
        case VK_OEM_5: return L"\\";
        case VK_OEM_3: return L"`";
        default: return Util::ToLowerW(Hotkey::KeyName(vk));
    }
}

bool SameName(const std::wstring& a, const std::wstring& b) { return Util::ToLowerW(Util::TrimW(a)) == Util::ToLowerW(Util::TrimW(b)); }
// Two contexts can clash on a key unless both are named and differ (the Edit page's key and the Color page's key)
bool Overlap(const std::wstring& a, const std::wstring& b) { return a.empty() || b.empty() || a == b; }

// JSON with comments and trailing commas (VS Code's settings files) -> plain JSON
std::string StripJsonc(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool str = false;
    const size_t bom = in.rfind("\xEF\xBB\xBF", 0) == 0 ? 3 : 0;   // saved "with BOM"
    for (size_t i = bom; i < in.size(); ++i) {
        const char c = in[i];
        if (str) {
            out += c;
            if (c == '\\' && i + 1 < in.size()) out += in[++i];
            else if (c == '"') str = false;
            continue;
        }
        if (c == '"') { str = true; out += c; continue; }
        if (c == '/' && i + 1 < in.size() && in[i + 1] == '/') { while (i < in.size() && in[i] != '\n') ++i; out += '\n'; continue; }
        if (c == '/' && i + 1 < in.size() && in[i + 1] == '*') { i += 2; while (i + 1 < in.size() && !(in[i] == '*' && in[i + 1] == '/')) ++i; ++i; continue; }
        out += c;
    }
    // trailing commas: ", ]" and ", }"
    std::string clean;
    clean.reserve(out.size());
    str = false;
    for (size_t i = 0; i < out.size(); ++i) {
        const char c = out[i];
        if (str) { clean += c; if (c == '\\' && i + 1 < out.size()) clean += out[++i]; else if (c == '"') str = false; continue; }
        if (c == '"') { str = true; clean += c; continue; }
        if (c == ',') {
            size_t j = i + 1;
            while (j < out.size() && (out[j] == ' ' || out[j] == '\t' || out[j] == '\r' || out[j] == '\n')) ++j;
            if (j < out.size() && (out[j] == ']' || out[j] == '}')) continue;
        }
        clean += c;
    }
    return clean;
}

// VS Code's "when" condition -> a context people recognise ("" = wherever VS Code decides)
std::wstring ContextFromWhen(const std::wstring& when) {
    if (when.find(L"terminalFocus") != std::wstring::npos) return L"Terminal";
    if (when.find(L"editorTextFocus") != std::wstring::npos) return L"Editor";
    if (when.find(L"explorerViewletFocus") != std::wstring::npos || when.find(L"filesExplorerFocus") != std::wstring::npos) return L"Explorer";
    if (when.find(L"inQuickOpen") != std::wstring::npos) return L"Quick open";
    return {};
}

// Takes `keys` away from a shortcut: its next key takes its place, or it's marked for removal (empty keys)
void DropKey(Shortcut& s, const std::wstring& keys) {
    s.moreKeys.erase(std::remove(s.moreKeys.begin(), s.moreKeys.end(), keys), s.moreKeys.end());
    if (s.keys != keys) return;
    if (s.moreKeys.empty()) { s.keys.clear(); return; }
    s.keys = s.moreKeys.front();
    s.moreKeys.erase(s.moreKeys.begin());
}

std::string ReadFile(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::wstring RoamingAppData() {
    wchar_t* roaming = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)) && roaming) out = roaming;
    CoTaskMemFree(roaming);
    return out;
}

} // namespace

std::wstring CanonicalChord(const std::wstring& text) {
    UINT mods = 0, vk = 0;
    if (!Hotkey::ParseChord(Util::TrimW(text), mods, vk) || vk == 0) return {};
    std::wstring out;
    if (mods & Hotkey::kModCtrl) out += L"ctrl+";
    if (mods & Hotkey::kModAlt) out += L"alt+";
    if (mods & Hotkey::kModShift) out += L"shift+";
    if (mods & Hotkey::kModWin) out += L"win+";
    const std::wstring key = KeyText(vk);
    if (key.empty()) return {};
    return out + key;
}

std::wstring NameFromCommand(const std::wstring& command) {
    std::wstring last = command;
    if (const size_t dot = last.find_last_of(L'.'); dot != std::wstring::npos) last = last.substr(dot + 1);
    std::wstring name = Words(last);   // camelCase and snake_case both become words
    if (name.size() > 7 && Util::ToLowerW(name.substr(name.size() - 7)) == L" action") name.resize(name.size() - 7);
    return name.empty() ? command : name;
}

std::vector<UserBinding> ParseVsCodeKeybindings(const std::string& json) {
    std::vector<UserBinding> out;
    const auto parsed = Util::JsonValue::parse(StripJsonc(json));
    if (!parsed || !parsed->is_array()) return out;
    for (size_t i = 0; i < parsed->size(); ++i) {
        const auto& item = (*parsed)[i];
        UserBinding b;
        b.command = Util::ToWide(item["command"].as_string());
        const std::wstring key = Util::ToWide(item["key"].as_string());
        b.context = ContextFromWhen(Util::ToWide(item["when"].as_string()));
        if (!b.command.empty() && b.command[0] == L'-') {
            b.remove = true;
            b.command = b.command.substr(1);
            b.keys = key.empty() ? std::wstring() : CanonicalChord(key);
            if (!b.command.empty() && (key.empty() || !b.keys.empty())) out.push_back(std::move(b));
            continue;
        }
        b.keys = CanonicalChord(key);   // two-step chords ("ctrl+k ctrl+s") can't be pressed as one: left out
        if (!b.command.empty() && !b.keys.empty()) out.push_back(std::move(b));
    }
    return out;
}

std::vector<UserBinding> ParseTelegramShortcuts(const std::string& json) {
    std::vector<UserBinding> out;
    const auto parsed = Util::JsonValue::parse(StripJsonc(json));
    if (!parsed || !parsed->is_array()) return out;
    for (size_t i = 0; i < parsed->size(); ++i) {
        const auto& item = (*parsed)[i];
        UserBinding b;
        b.keys = CanonicalChord(Util::ToWide(item["keys"].as_string()));
        if (b.keys.empty()) continue;
        if (item.contains("command") && item["command"].is_string()) b.command = Util::ToWide(item["command"].as_string());
        out.push_back(std::move(b));   // no command: whatever was on these keys is removed
    }
    return out;
}

void ApplyUserBindings(std::vector<Shortcut>& list, const std::vector<UserBinding>& user) {
    for (const auto& u : user) {
        if (u.remove) {   // "-command": its default keys (or just these) stop working
            for (auto& s : list) {
                if (s.command != u.command) continue;
                if (u.keys.empty()) { s.keys.clear(); s.moreKeys.clear(); }
                else DropKey(s, u.keys);
            }
            continue;
        }
        if (u.keys.empty()) continue;
        // the keys now belong to the user's command where it applies: everywhere, or only in its own context (a
        // terminal-only binding leaves the editor's use of the same keys alone)
        for (auto& s : list) {
            if (s.command == u.command && !u.command.empty()) continue;
            if ((s.keys == u.keys || std::find(s.moreKeys.begin(), s.moreKeys.end(), u.keys) != s.moreKeys.end()) &&
                (u.context.empty() || s.context == u.context))
                DropKey(s, u.keys);
        }
        if (u.command.empty()) continue;
        auto it = std::find_if(list.begin(), list.end(), [&](const Shortcut& s) { return s.command == u.command; });
        if (it != list.end()) {
            // your key first; the default keeps working unless you removed it
            if (it->keys != u.keys) {
                if (!it->keys.empty()) it->moreKeys.insert(it->moreKeys.begin(), it->keys);
                it->moreKeys.erase(std::remove(it->moreKeys.begin(), it->moreKeys.end(), u.keys), it->moreKeys.end());
                it->keys = u.keys;
            }
            continue;
        }
        Shortcut s;
        s.group = L"Your keys";
        s.name = NameFromCommand(u.command);
        s.keys = u.keys;
        s.context = u.context;
        s.command = u.command;
        list.push_back(std::move(s));
    }
    list.erase(std::remove_if(list.begin(), list.end(), [](const Shortcut& s) { return s.keys.empty(); }), list.end());
}

void Merge(std::vector<Shortcut>& list, const std::vector<Shortcut>& more) {
    for (const auto& m : more) {
        if (m.keys.empty()) continue;
        bool skip = false;
        for (const auto& s : list) {
            const bool sameCommand = (!m.command.empty() && m.command == s.command) || (SameName(m.name, s.name) && Overlap(m.context, s.context));
            const bool keyTaken = (s.keys == m.keys || std::find(s.moreKeys.begin(), s.moreKeys.end(), m.keys) != s.moreKeys.end()) && Overlap(m.context, s.context);
            if (sameCommand || keyTaken) { skip = true; break; }
        }
        if (!skip) list.push_back(m);
    }
}

std::vector<Shortcut> ForApp(const std::wstring& exe, std::wstring* source, bool* fromSettings) {
    std::vector<Shortcut> out;
    if (source) source->clear();
    if (fromSettings) *fromSettings = false;
    const std::wstring roaming = RoamingAppData();
    if (exe == L"resolve" && !roaming.empty()) {
        // the whole keymap: every command and the key it has now
        out = ParseResolvePreset(ReadFile(roaming + L"\\Blackmagic Design\\DaVinci Resolve\\Preferences\\keyboard.preset.xml"));
        if (!out.empty()) {
            if (source) *source = L"your Resolve keyboard settings";
            if (fromSettings) *fromSettings = true;
            return out;
        }
    }
    out = BuiltIn(exe);
    if (!out.empty() && source) *source = L"Wincast's list of the default keys";
    // apps that keep only your changes in a file: the defaults with your changes on top
    struct OwnFile { const wchar_t* exe; const wchar_t* path; bool telegram; };
    static const OwnFile kFiles[] = {
        { L"code", L"\\Code\\User\\keybindings.json", false }, { L"code - insiders", L"\\Code - Insiders\\User\\keybindings.json", false },
        { L"cursor", L"\\Cursor\\User\\keybindings.json", false }, { L"windsurf", L"\\Windsurf\\User\\keybindings.json", false },
        { L"antigravity", L"\\Antigravity\\User\\keybindings.json", false }, { L"vscodium", L"\\VSCodium\\User\\keybindings.json", false },
        { L"codium", L"\\VSCodium\\User\\keybindings.json", false }, { L"telegram", L"\\Telegram Desktop\\tdata\\shortcuts-custom.json", true },
    };
    for (const auto& f : kFiles) {
        if (exe != f.exe || roaming.empty()) continue;
        const std::string text = ReadFile(roaming + f.path);
        if (text.empty()) break;
        const auto user = f.telegram ? ParseTelegramShortcuts(text) : ParseVsCodeKeybindings(text);
        if (user.empty()) break;
        ApplyUserBindings(out, user);
        if (source) *source = f.telegram ? L"Telegram's defaults and your shortcuts file" : L"the default keys and your keybindings.json";
        if (fromSettings) *fromSettings = true;
        break;
    }
    return out;
}

} // namespace Wincast::Engine::AppShortcuts
