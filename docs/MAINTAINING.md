# Maintaining the website (maintainers only)

This page is not published (`exclude_docs` in `mkdocs.yml`).

## When it goes live

The site publishes with **1.4.0**: the Pages workflow deploys on every push
to `main`, and the first one is the 1.4.0 release merge. Until then the docs
build only as a pull request check.

At publish time:

1. Repo Settings > Pages > Source: **GitHub Actions**.
2. Merge the 1.4.0 release into `main` (or run the Pages workflow by hand on
   `main`) and check <https://kim2091.github.io/New-Vegas-RTX/>.
3. Turn off the old GitHub wiki so there is only one: first replace the
   wiki's Home page with a link to the site, then Settings > Features >
   untick **Wikis**. Set the repo's About > Website to the site URL.
4. Remove the `TODO(user)` comments about the site URL in `mkdocs.yml` and
   `README.md` once it is confirmed.

## Still open

- Screenshots for the home page: see the `TODO(user)` comment in
  `docs/index.md`.
- Recheck the uninstall list (`docs/getting-started/uninstall.md`) against
  the 1.4.0 package; it was made from the 1.3.0 zip.
