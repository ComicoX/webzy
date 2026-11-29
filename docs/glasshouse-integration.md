# Glasshouse integration — Webzy side, protocol 1

Webzy remains standalone. No plugin, mandatory Glasshouse package, network service, or build/deployment change. Webzy provides the TV-side bridge for the optional Glasshouse overlay and manual shortcuts only. No power-on or global remote routing. Desktop does not enable the bridge. Software update integration with Glasshouse is not implemented; use Webzy’s own Settings → Account controls.

## Private local interface

Default TV directory: `/media/developer/temp/dev.webzy.app-config` (or Webzy's `WEBZY_CONFIG_DIR`). Keep directory permissions 0700, file permissions 0600. Only a trusted, local Glasshouse service with access to this directory should use the interface. Do not expose the directory through HTTP, change its permissions, or read/copy Webzy's credentials. Use atomic same-directory renames when writing commands, with the directory owner's UID. Never accept mailbox commands from untrusted remote clients.

- `glasshouse-home.json`: protocol `version: 1`, `updated` epoch seconds, opaque `scope`, arrays `continueWatching`, `recentlyAdded`. Items contain `id`, `type`, `title`, `showTitle`, `year`, `duration` and `offset` in milliseconds, `addedAt` epoch seconds and optional `artwork`. Recent items combine movie/show shelves, newest first, deduplicated, up to 50 per row. Continue Watching comes first. Scope identifies the selected server and last-used profile. Snapshot is invalidated on account/server/profile changes. A missing snapshot means show an empty/launch-Webzy state; do not use another profile's data.
- `artwork-cache/<artwork>`: optional existing cache file. Accept only a basename matching `[0-9a-f]{1,16}\.img`; missing images get placeholders. Never construct authenticated URLs from snapshot values. A refresh request can warm artwork for the first 25 items in each row, subject to normal cache limits. Snapshot is not a background Plex service.
- `glasshouse-status.json`: `version`, `pid`, `ready`, `scope`, `liveAvailable`, `liveActive`, `channel`, `screen`, `lastCommandId`, `lastCommandResult`, `updated`. Published on state changes, removed on clean exit. Do not infer process liveness from the file alone: verify PID/executable before treating the process as running. `liveAvailable` is playback capability, not a guarantee a tuner is available.
- `glasshouse-command.json`: single outstanding request. Maximum 4096 bytes. JSON object with integer `version:1`, integer `expires` (epoch seconds, now through now+120), `requestId` (unique 1–64 ASCII letters/digits/underscore/hyphen), `action`, optional `scope`, and `id` for `open`. Write atomically. Wait for acknowledgement before another request; expired or malformed requests are discarded. Immediate duplicate IDs are ignored. Never send URLs, file paths or arbitrary launch arguments.

Example (replace expiry and scope at runtime):

```json
{"version":1,"expires":1700000060,"requestId":"manual-1","action":"liveManual"}
```

Actions:

| Action | Behavior |
|---|---|
| `liveManual` | Explicitly open Live TV, tuning the last successfully presented channel when available; otherwise retain the normal Live TV UI. |
| `open` | Require exact snapshot scope and numeric local rating key from current loaded Home shelves; open detail. Exit live cleanly if necessary. |
| `refresh` | Refresh local Home data and bounded artwork cache, when Home is available. |

Results include `accepted`, `disabled`, `busy`, `notReady`, `scopeMismatch`, `notFound`, `unavailable`, `expired`. Accepted means dispatched, not proof of successful tuning; check `liveActive` and `channel` for actual playback readiness. Incompatible/missing bridge: keep original Glasshouse behavior. Automatic startup, guide and channel mailbox commands are no longer supported. Do not force Back into a player that is not playing.

The Glasshouse adapter can write the mailbox before requesting normal SAM launch (`dev.webzy.app`); Webzy defers processing while its Boot screen is active. Do not override the normal sign-in flow. The Glasshouse fork owns overlay scrolling and compatibility fallback. The automatic Live TV startup setting has been removed. No firmware patches or privilege changes are required by Webzy itself.

Hardware acceptance pending: actual process launch/foreground events, service file ownership and permissions, cached artwork rendering, real TV playback and volume.
