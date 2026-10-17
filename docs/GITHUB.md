# GitHub integration

freecoder ships an optional GitHub integration that authenticates with a GitHub
App using the **OAuth device flow** and exposes the GitHub REST API as tools the
agent can call. It covers repositories, issues, pull requests, releases, search
and Actions workflows/runs.

The integration is **disabled by default** and only registers tools when
`github.enabled` is true.

## Configuration

All settings live under the `github` section and are resolved through the normal
layered configuration (defaults → project file → user file → environment).

```jsonc
// freecoder.jsonc
{
  "github": {
    "enabled": true,
    "app_id": 5355785,
    "client_id": "Iv1.xxxxxxxxxxxx",
    "client_secret": "…",              // optional
    "token": "ghu_…",                  // optional: pre-seeded token (CI)
    "api_url": "https://api.github.com",
    "oauth_url": "https://github.com",
    "token_path": "~/.config/freecoder/github-token.json",
    "docs_dir": "no-commit/github",
    "poll_timeout_seconds": 120
  }
}
```

Every key is also settable through the environment:

```bash
export FREECODER__GITHUB__ENABLED=true
export FREECODER__GITHUB__CLIENT_ID=Iv1.xxxxxxxxxxxx
```

| Key | Default | Meaning |
| --- | --- | --- |
| `enabled` | `false` | Master switch. When false no GitHub tools are registered. |
| `app_id` | `5355785` | GitHub App id (informational; used in the User-Agent and token cache). |
| `client_id` | — | OAuth client id of the GitHub App. **Required** for the device flow. |
| `client_secret` | — | OAuth client secret. Not needed for device flow, but required for refresh/rotation exchanges. |
| `token` | — | A pre-existing user access token. When set, authentication is skipped. |
| `scope` | — | Optional OAuth scopes to request. GitHub Apps normally rely on app permissions, so leave unset. |
| `api_url` | `https://api.github.com` | REST API base URL (set for GitHub Enterprise). |
| `oauth_url` | `https://github.com` | Web/OAuth base URL used by the device flow. |
| `token_path` | `$XDG_CONFIG_HOME/freecoder/github-token.json` | Where the access token is cached (mode `0600`). |
| `docs_dir` | `no-commit/github` | Directory of scraped REST API reference used by `github.docs.search`. |
| `poll_timeout_seconds` | `120` | How long `github.auth.complete` waits for the user to authorize. |

## Authentication

The device flow needs a GitHub App with **device flow enabled** and a
`client_id`. `client_secret` is optional for this flow.

1. **Start** — call the `github.auth.begin` tool. It returns a `user_code` and a
   `verification_uri`, and remembers a pending `device_code`.

   ```json
   {
     "user_code": "WXYZ-1234",
     "verification_uri": "https://github.com/login/device",
     "expires_in": 900,
     "interval": 5
   }
   ```

2. **Authorize** — open `verification_uri` in a browser and enter `user_code`.

3. **Finish** — call `github.auth.complete`. It polls the token endpoint until
   the user authorizes (or the timeout elapses) and caches the token to
   `token_path`.

Once a token is cached it is loaded automatically on the next start, so the flow
only runs once. Use `github.auth.status` to inspect the current state, and
`github.auth.logout` to forget the token.

For headless/CI use, set `github.token` (or `FREECODER__GITHUB__TOKEN`) and skip
the flow entirely.

## Tools

### Authentication

| Tool | Purpose |
| --- | --- |
| `github.auth.status` | Report whether a token is available, plus configuration. |
| `github.auth.begin` | Start the device flow; returns the user code + URL. |
| `github.auth.complete` | Poll until authorized, then cache the token. |
| `github.auth.logout` | Delete the cached token. |

### Raw API

| Tool | Purpose |
| --- | --- |
| `github.request` | Any authenticated REST call: `method`, `path`, optional `query` and `body`. |
| `github.docs.search` | Search the bundled REST API reference (`docs_dir`) for a query. |

### Repositories

`github.repo.get`, `github.repo.list`, `github.repo.list_for_user`,
`github.repo.create`, `github.repo.update`, `github.repo.branches`,
`github.repo.branch`, `github.repo.commits`, `github.repo.contents`,
`github.repo.contents.put`, `github.repo.collaborators`.

### Issues

`github.issue.list`, `github.issue.get`, `github.issue.create`,
`github.issue.update`, `github.issue.comment`, `github.issue.comments`.

### Pull requests

`github.pull.list`, `github.pull.get`, `github.pull.create`,
`github.pull.update`, `github.pull.merge`, `github.pull.files`,
`github.pull.reviews`, `github.pull.review`.

### Actions / workflows

`github.workflow.list`, `github.workflow.get`, `github.workflow.dispatch`,
`github.workflow.runs`, `github.run.list`, `github.run.get`, `github.run.jobs`,
`github.run.logs`, `github.run.rerun`, `github.run.rerun_failed`,
`github.run.cancel`, `github.run.artifacts`.

### Releases, users and search

`github.release.list`, `github.release.create`, `github.user.get`,
`github.user.get_by_name`, `github.search.repos`, `github.search.code`,
`github.search.issues`.

Each endpoint tool takes its path parameters as top-level string fields (for
example `owner`, `repo`, `issue_number`) plus any documented query parameters,
and an optional `body` object for write operations. Responses are returned as
`{ "ok", "status", "data" }`, so a caller can inspect non-2xx API payloads.

## API reference

`github.docs.search` searches a directory of scraped GitHub REST API
documentation (default `no-commit/github`). Point `github.docs_dir` at your own
copy if you keep the reference elsewhere.

## Building

The integration requires libcurl (the same optional dependency as the `web.fetch`
tool). When libcurl is unavailable the `freecoder_github` library, the tools and
the CLI wiring are omitted automatically.
