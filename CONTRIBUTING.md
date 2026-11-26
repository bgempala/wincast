# Contributing to Wincast

Thanks for helping. Bug reports, ideas and pull requests are all welcome.

## Reporting bugs and ideas

The quickest way is **Send feedback** inside Wincast (type `feedback`, or Settings › About). It can attach diagnostics after showing you exactly what will be sent. Developers can also open a GitHub issue. Security problems go through [SECURITY.md](SECURITY.md), never a public issue.

## Building

Requirements: Windows 11, Visual Studio 2022 or newer (or Build Tools) with the "Desktop development with C++" workload, and CMake (included with Visual Studio).

```
build.bat
build\Release\wincast_tests.exe
```

Set `WINCAST_NO_DESKTOP=1` before running the tests unless you're happy for one test to take the foreground and use your clipboard.

## House rules for code

- **Memory and speed come first.** Wincast idles at about 9 MB. Anything that loads a large Windows component (WinRT, OLE DB, WMI, shell icon extraction) runs in a short-lived helper process, not in `Wincast.exe`. Measure before and after with `tests\live\mem_probe.ps1`.
- **Safety rules live in code, not in prompts.** The AI's limits (`AiTools::Classify`, `FileOps`, `Sandbox`, `McpClient::Assess`) must hold for any model. Don't weaken them to make a model "work better".
- **Never log user content.** No typed text, clipboard, AI text, file names or window titles in logs.
- Pure logic goes in `COMMON_SOURCES` with unit tests in `tests/test_main.cpp`. UI screens can be rendered to PNG with `wincast_snap.exe` so they can be checked without the live window.
- Keep the UI wording plain and honest: say what happens, say what goes off the PC.

## Pull requests

- One topic per pull request, with tests for logic changes. All unit tests must pass.
- By contributing you agree that your contribution is licensed under the project's license (GPL-3.0).
- **Sign off every commit** (Developer Certificate of Origin, https://developercertificate.org/) by adding a line like this to the commit message (`git commit -s` does it for you):

  ```
  Signed-off-by: Your Name <your.email@example.com>
  ```

  It certifies that you wrote the change or otherwise have the right to submit it under the project's license.
