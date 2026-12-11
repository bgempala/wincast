#pragma once
// Version shown in the executables' Properties > Details tab.
// Programs with no name, description or version look suspicious to antivirus
// machine-learning scanners (Defender quarantined an unlabelled build in Nov 2026).

#define WINCAST_VERSION_MAJOR 0
#define WINCAST_VERSION_MINOR 9
#define WINCAST_VERSION_PATCH 4
#define WINCAST_VERSION_BUILD 0

// Public pages (GitHub Pages from the repo's site/ folder)
#define WINCAST_WEBSITE_URL L"https://bgempala.github.io/wincast/"

#define WINCAST_STR2(x) #x
#define WINCAST_STR(x) WINCAST_STR2(x)
#define WINCAST_VERSION_STRING                                                     \
    WINCAST_STR(WINCAST_VERSION_MAJOR) "." WINCAST_STR(WINCAST_VERSION_MINOR) "." \
    WINCAST_STR(WINCAST_VERSION_PATCH) "." WINCAST_STR(WINCAST_VERSION_BUILD)
