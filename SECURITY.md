# Security policy

Wincast runs on your desktop with a global keyboard hook, reads text from other apps when you ask it to, and has an AI assistant that can act on your PC within fixed limits. Security reports are taken seriously.

## Reporting a vulnerability

**Please don't open a public issue for security problems.** Report them privately instead:

- Use GitHub's **"Report a vulnerability"** button on the repository's *Security* tab (private vulnerability reporting), or
- email the support address listed on the website, with "SECURITY" in the subject.

Please include the Wincast version (Settings › About), your Windows build, what an attacker could do, and the steps to reproduce. You'll get an acknowledgement within a few days. A fix ships through the Microsoft Store as soon as it is ready, and you'll be credited in the changelog unless you'd rather not be.

## What counts

Examples of what is in scope:
- A way for text the AI reads (a web page, file, clipboard, screenshot or connector result) to make Wincast do something the user didn't ask for that the rules should have stopped: deleting files, sending messages, running programs, typing into terminals, reaching outside the sandbox.
- Escaping the low-integrity sandbox used by the AI's command tool.
- Reading saved API keys, clipboard history or chats from another user account.
- Anything that makes Wincast load code from a location a normal user can write to without the user setting it up.

Out of scope: problems that need an attacker who already runs code as you, social-engineering the user into approving a step Wincast clearly asked about, and denial of service against your own PC.

## Supported versions

Only the latest version from the Microsoft Store receives fixes.
