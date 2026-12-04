# DjehutiCAD: website publishing

How a DjehutiCAD release reaches the LagDaemon website (lagdaemon.com), how to operate it, and how to fix it.
Written so another engineering agent can run and maintain it without rediscovering the architecture.
Reference implementation: **Djehuti Station** (`wwestlake/CreationStation`, `.github/workflows/release.yml`).
This file contains no secrets; it names where they live.

## 1. How it works

```
git tag djehuti-cad-vX.Y.Z  ->  GitHub Actions (release.yml)  ->  GitHub Release + <tag>.zip asset
                                                                       |
                         GitHub "release" webhook (signed, HMAC-SHA256) |
                                                                       v
   https://lagdaemon.com/djehuti/api/webhooks/github/releases   (Djehuti.Api, Program.fs)
        finds the product by repo + tag prefix, verifies the signature with that product's secret,
        upserts the release and its asset URLs into the website database
                                                                       |
                                                                       v
   https://lagdaemon.com/djehuti/api/products/djehuti-cad/releases   (and the site's downloads page)
```

The website never stores the binaries. Assets are public GitHub release URLs.
`action: deleted` or `unpublished` removes a release from the website.

## 2. The facts

| Item | Value |
| --- | --- |
| Product slug | `djehuti-cad` |
| Product name | DjehutiCAD |
| GitHub repo | `wwestlake/DjehutiCAD` (public, default branch `main`) |
| Tag prefix | `djehuti-cad-v` (tags look like `djehuti-cad-v0.1.0`, `djehuti-cad-v0.1.0-beta`) |
| Asset naming | `<tag>.zip` (same convention as Station) |
| Webhook URL | `https://lagdaemon.com/djehuti/api/webhooks/github/releases` |
| Webhook on the repo | id `720587148`, content type `json`, event `release` only |
| Registered | 2026-12-04 |

Prerelease rules (same as Station): an explicit channel in the tag (`-beta`, `-rc.1`) is a prerelease; with no channel,
`0.0` to `0.4` is alpha and `0.5`+ is beta (both prerelease); `1.0.0` and up is stable.

## 3. Website database registration

The website database is PostgreSQL database `djehuti` on the kwestkarz.com host. Registration is one row in `products`
(`slug, name, description, required_tier_id, active, github_owner, github_repo, github_webhook_secret, github_tag_prefix`).
`github_webhook_secret` is a per-product 64-hex-character secret; GitHub signs every delivery with it.

The row was created with the website repo's migration `migrations/20261204_djehuti_cad_product.sql`
(repo `D:\000 LLM Data System\djehuti`, same pattern as `20260826_creation_developer_product.sql`).
The migration takes the secret as a psql variable and is idempotent (`ON CONFLICT (slug) DO UPDATE`):

```
# generate a secret in memory, then feed "\set webhook_secret '<secret>'" + the migration file to psql over ssh stdin
ssh -i "D:\000 LLM Data System\.ssh\KwestKarz.pem" ubuntu@kwestkarz.com "sudo -u postgres psql -d djehuti -v ON_ERROR_STOP=1 -f -"
```

Do not pass the secret on a command line, and do not log it. The GitHub webhook and the database row must carry the **same**
secret. To read the stored secret (for example to recreate the webhook) select `github_webhook_secret` over ssh and pipe it
straight into the consumer without printing it.

Check the row (does not reveal the secret):

```
select slug,name,active,github_owner,github_repo,github_tag_prefix,(github_webhook_secret is not null) has_secret
from products where slug='djehuti-cad';
```

Several products may share a repo only if each has a distinct tag prefix; one repo has one webhook secret.
Do not modify other products' rows.

## 4. Server access and credentials

- The application lagdaemon.com runs on the host kwestkarz.com. SSH: `ubuntu@kwestkarz.com` with the PEM key at
  `D:\000 LLM Data System\.ssh\KwestKarz.pem` (the only valid copy). Webmaster rules are in
  `D:\000 LLM Data System\djehuti\AGENTS.md`.
- The master credentials index is `D:\CreationSuite-Workspaces\CREDENTIALS-MASTER.txt` (host, database and AWS S3 access).
  Read values from it when needed; never copy them into repos, docs, logs or chat.
- GitHub: the machine's `gh` CLI is authenticated as the repo owner (re-login: `gh auth login -h github.com --git-protocol https --web`).
- Website code and deploys live in `D:\000 LLM Data System\djehuti`; deploys go only through its GitHub Actions pipeline
  (`develop` to `main` by PR merged by the owner). Release publishing needs **no website deploy**.

## 4a. Prerequisites for the CI build (in place as of 2026-12-04)

`release.yml` mirrors Station's workflow and restores big dependencies from the S3 bucket `creation-suite-build-cache`
(region us-east-2) instead of building them:

1. Repository secrets on `wwestlake/DjehutiCAD`: `AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY` - **set**. GitHub has no
   account-level Actions secrets for a personal account, so every app repo holds its own copy. The documented way to set
   them is `DjehutiSuite\scripts\Sync-GitHubSecrets.ps1` (values come from `CREDENTIALS-MASTER.txt`, never printed):
   `Sync-GitHubSecrets.ps1 -Repo DjehutiCAD`. (Its multi-repo discovery mode is not working yet; use `-Repo`.)
2. `dcad-deps/occt-win64-release.tar` (Open CASCADE `inc` + `win64/vc14/lib`, 247 MB) - **uploaded**.
3. `dcad-deps/lib3mf-sdk.tar` (lib3mf SDK, 30 MB) - **uploaded**.
4. The LLVM archive `vcpkg-cache/llvm-vcpkg-x64-windows.tar` already exists (shared with Station and Engine). Never rebuild LLVM.

There is no `aws` CLI on the development machine. Archives were uploaded with `curl --aws-sigv4` (signed PUT,
`x-amz-content-sha256: UNSIGNED-PAYLOAD`) using the credentials file, never printing the values.
The workflow itself has still never run on a GitHub runner, and the Release configuration of DjehutiCAD has not yet been
built (daily work uses Debug), so expect first-run fixes in "Configure CMake", "Build app" and "Stage release package".

## 5. Releasing

**Automated (target path).** Merge the work to `main`, then:

```
git tag djehuti-cad-v0.1.0 origin/main        # or the exact commit to ship
git push origin djehuti-cad-v0.1.0
```

The workflow builds, zips `<tag>.zip`, creates the GitHub release; the webhook lists it on the website.
Never reuse or move a tag; a bad release gets a new version.

**Manual (works today).** Build Release locally, stage exactly the files to ship into a folder, then:

```
powershell -File scripts\publishing\Publish-Release.ps1 -Version 0.1.0-beta -StageDir D:\path\to\stage -Notes "What changed."
```

It validates the version, zips `<tag>.zip`, creates the tag and release, and waits until the website lists the release
and the asset (fails with guidance after 60 s).

## 6. Refreshing the website without a new version

`scripts\publishing\Resync-Website.ps1` re-sends a release to the website exactly as the webhook does:

```
powershell -File scripts\publishing\Resync-Website.ps1 -Tag djehuti-cad-v0.1.0     # newest release if -Tag is omitted
powershell -File scripts\publishing\Resync-Website.ps1 -Tag djehuti-cad-v0.1.0 -Remove   # take it off the website (GitHub untouched)
```

Use it after editing release notes or replacing assets on GitHub, or after a missed delivery. It reads the release from
GitHub, reads the product secret from the database over SSH (memory only), posts the signed payload, and verifies the
website's listing. No tag, no version bump and no website deploy are involved.
Alternative: GitHub, repo Settings, Webhooks, the hook, Recent Deliveries, Redeliver (deliveries are kept about 30 days).

## 7. Verification (what was tested on 2026-12-04)

- Webhook creation ping: HTTP 200 (signature and secret match).
- A test prerelease with an asset: appeared in `https://lagdaemon.com/djehuti/api/products/djehuti-cad/releases` within seconds.
- Redelivery of the `published` event: HTTP 200, release still listed.
- `Publish-Release.ps1`: created tag, release and zip; website listed it.
- Notes edited on GitHub, `Resync-Website.ps1`: website showed the new notes, no new release. `-Remove`: removed from the website.
- All test releases and tags were deleted; the website and GitHub were left with no DjehutiCAD releases.
- Not verified: the GitHub Actions build (see 4a).

To re-verify at any time:

```
curl -s https://lagdaemon.com/djehuti/api/products/djehuti-cad/releases
gh api repos/wwestlake/DjehutiCAD/hooks/720587148/deliveries --jq '.[]|{event,action,status_code}'
```

## 8. Troubleshooting

| Symptom | Cause / action |
| --- | --- |
| Release on GitHub, not on the website | Check recent deliveries (above). 401: secret mismatch (webhook secret differs from the database row; recreate the hook with the stored secret). 404 "No product is linked": repo or `github_*` columns wrong. 400 "No product's tag prefix matches": tag does not start with `djehuti-cad-v`. Then run `Resync-Website.ps1`. |
| Website API returns 404 for the product | Product row missing or `active = false`; re-run the migration. |
| Website lists the release but no assets | Assets were attached after the first event; run `Resync-Website.ps1 -Tag ...`. |
| Workflow stops at "Restore prebuilt dependencies" | Prerequisites in 4a are missing. |
| `ssh` fails | Use only the PEM at `D:\000 LLM Data System\.ssh\KwestKarz.pem`; user `ubuntu`; host `kwestkarz.com`. |
| A step fails twice with no clear cause | Stop and ask the owner; do not try a third approach (website repo rule). |

Server-side logs: the website service logs webhook outcomes with the prefix `[GithubReleases]`
(`journalctl -u djehuti-api` on the host; unit file in the website repo `docs/deploy/djehuti-api.service`).

## 9. Scope

This covers DjehutiCAD publication only. It does not change other products, the website's structure, or its deployment.
