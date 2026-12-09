# MLESP offsets server

Keeps the field offsets out of the binary you ship. The launcher asks the server
for the offsets of the build it detected; the server only answers customers with
a valid KeyAuth licence. That is what makes a leaked key revocable and the
offsets non-copyable, and it removes the ~2 minute cold scan from startup.

The admin page is at `/` once deployed - you paste a build tag and its offsets,
that is the whole workflow.

## What you need

- Node.js 18+
- A free Cloudflare account
- Your KeyAuth app name, owner id, and version (already in `mlesp_auth.ini`)

## Setup

**1 - Install and log in**

```
cd server
npm install -g wrangler
wrangler login
```

**2 - Create the storage**

```
wrangler kv namespace create OFFSETS
```

It prints an id. Put it in `wrangler.toml` where `PASTE_ID_...` is.

**3 - Add the secrets**

```
wrangler secret put KEYAUTH_NAME      # mlesp
wrangler secret put KEYAUTH_OWNERID   # TJhA3qwyEr
wrangler secret put KEYAUTH_VER       # 1.0
wrangler secret put ADMIN_TOKEN       # anything long and random you invent
```

Pick your own `ADMIN_TOKEN`. Anyone who has it can edit your offsets, so keep it
out of the repo. Note this is separate from the KeyAuth *secret*, which is only
ever used by the client here - do not put it in this Worker.

**4 - Deploy**

```
wrangler deploy
```

It prints a URL like `https://mlesp-offsets.yourname.workers.dev`. That is your
website. Open it and paste `ADMIN_TOKEN` at the top.

**5 - Add a build**

You need a build tag and its offsets. Both come from the daemon:

- Build tag: the daemon prints it on every start, e.g.
  `loaded cached layout (liblogic.so=...;libil2cpp.so=...;libunity.so=...;)`
- Offsets: from a full discovery run in the log, e.g. `se fields camp=0xd0 ...`

Open the admin page, paste the tag and the offsets as JSON, hit Save.

Current values, if you need a starting point:

```json
{
  "show": "0x68",
  "logicFighter": "0x3B8",
  "camp": "0xD0",
  "hp": "0x1A4",
  "hpMax": "0x1A8",
  "actorId": "0x68",
  "id": "0x18C",
  "pos": "0x3F4"
}
```

## Checking it works

```
curl -H "X-License: YOURKEY" -H "Hwid: YOURHWID" \
  "https://YOURURL/api/offsets?build=PASTE_BUILD_TAG"
```

- `200` with the offsets - licence good
- `403` - licence rejected
- `404` - no offsets stored for that build

## Adding it to the launcher

Put the Worker URL in `mlesp_auth.ini`:

```ini
offsets_url=https://YOURURL/api/offsets
```

Then wire `shared/Offsets.cpp` (not written yet) to call it at startup with the
detected build tag and push the result to the daemon. Until that step exists the
server works but nothing calls it.

## Notes and limits

- Check the licence *before* returning offsets. If you check afterwards, the
  endpoint leaks offsets to anyone who can reach it.
- KV reads are eventually consistent, so a build you just saved may take a few
  seconds to serve. The admin page handles that by not caching.
- The endpoint returns a `build` mismatch as `404`, not `403`, so a customer
  running an old game build sees "pending update" rather than "licence invalid".
  Add a build you know is stale first when testing so you can tell the two apart.
- The KV namespace is not secret. The licence check is the only thing standing
  between a stranger and your offsets, so treat `ADMIN_TOKEN` as the real
  credential.