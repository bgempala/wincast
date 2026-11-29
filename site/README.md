# Wincast website

The public website for Wincast: plain HTML pages and one stylesheet, served by GitHub Pages. No build step, no JavaScript, no analytics, no external fonts or CDNs. Light and dark follow the visitor's system setting (`prefers-color-scheme`).

| File | Page |
|---|---|
| `index.html` | Home: what Wincast is, Store and GitHub buttons |
| `privacy.html` | Privacy policy (the URL goes in the Store listing) |
| `help.html` | Getting started, AI setup, controller, FAQ |
| `changelog.html` | Release notes |
| `support.html` | Feedback, email, GitHub issues (the support URL for the Store listing) |
| `licenses.html` | GPL-3.0, name/logo, third-party note |
| `style.css` | Shared styles for every page |
| `og.png` | The 1200 x 630 link preview image (Open Graph / Twitter card tags in `index.html`), made by `python packaging/make-og-image.py` |

Store links on the site carry `?cid=site`, so Partner Center counts visits that came from the site (Acquisitions > App page views and conversions by campaign ID).

The header and footer are copied into every page (there is no templating). When you change a nav link, change it in all six files.

## Publishing with GitHub Pages

GitHub Pages can serve from the repository root or from a folder named `/docs`, but not from `/site` directly. Two ways:

**A. GitHub Actions (keeps the folder name):**

1. Add `.github/workflows/pages.yml` to the repository:

   ```yaml
   name: Pages
   on:
     push:
       branches: [main]
       paths: ["site/**"]
     workflow_dispatch:
   permissions:
     contents: read
     pages: write
     id-token: write
   concurrency: { group: pages, cancel-in-progress: true }
   jobs:
     deploy:
       runs-on: ubuntu-latest
       environment: { name: github-pages, url: "${{ steps.deployment.outputs.page_url }}" }
       steps:
         - uses: actions/checkout@v4
         - uses: actions/configure-pages@v5
         - uses: actions/upload-pages-artifact@v3
           with: { path: site }
         - id: deployment
           uses: actions/deploy-pages@v4
   ```

2. In the repository on GitHub: **Settings › Pages › Build and deployment › Source: GitHub Actions**.
3. Push to `main` (or run the workflow by hand). The site appears at `https://<user>.github.io/<repo>/`.

**B. Branch deploy:** rename the folder to `docs/` (the repository already has a `docs/` folder for developer notes, so those would have to move), then **Settings › Pages › Source: Deploy from a branch**, branch `main`, folder `/docs`.

For a custom domain, add it under Settings › Pages and put a `CNAME` file containing the domain in this folder.

After publishing, use these in Partner Center:
- Privacy policy URL: `https://<site>/privacy.html`
- Support URL: `https://<site>/support.html`
- Website: `https://<site>/`

## Placeholders to fill before publishing

All filled in: the support address (`wincastlauncher@outlook.com`) and the Store listing (`https://apps.microsoft.com/detail/9N3SW138BSC0`). Each release adds a section at the top of `changelog.html`, matching `CHANGELOG.md`.

## Check against the shipped build

The pages describe Wincast 0.9 as planned. Before publishing, check these still match the build that goes to the Store, and edit the pages if not:

- Privacy: currency rates are fetched only when a currency is typed; clipboard history is off until turned on; logs contain no user content; IP addresses are not stored by the feedback Worker. If an automatic crash-report switch ships (even off by default), add it to the "Feedback and crash reports" section.
- Privacy › Deleting your data: whether turning clipboard history off also clears it, and whether there is a "clear all" button.
- Help: the welcome steps, the alternative activation keys (Alt+Space, Ctrl+Space), tray menu items (Pause shortcuts, Quit), the `quit wincast` and `feedback` commands, Settings › About › Open logs folder.
- Help › controller: the default layout and the View+Menu wake combo.

## Checking the pages locally

Open `index.html` in a browser straight from disk; everything is relative, so links work without a server. To see the dark theme, switch Windows to dark mode or use the browser's developer tools (Rendering › Emulate CSS `prefers-color-scheme`).
