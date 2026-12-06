# Webzy media provider — local integration contract (protocol 1)

A third-party launcher may reuse Webzy's last authorized profile's combined Plex/Emby Continue Watching and Recently Added movie/show rows. Webzy publishes the same snapshots on webOS even when its own Home overlay or Live TV replacement is disabled. Start full Webzy and let its Home load to populate the cache; data can be stale or empty while Webzy is closed, changing profiles, offline or not signed in. Emby items share the existing rows; there are no dedicated provider rows. The adapter does not query media servers directly.

## Host adapter

`launcher/helper/bridge.js` is GPL-3.0-or-later JavaScript for a trusted TV-local Node host, with a media-only `mediaProvider(configDirectory)` export. The installed helper path is `/var/lib/webzy-launcher/bridge.js` (when the optional helper is installed). A third-party developer may instead bundle this module from the matching Webzy source, retaining its license. It does not need to own the Home key, start Webzy Bar or enable Live TV replacement. The trusted host must already have legitimate access to Webzy's owner-only configuration directory. Ordinary jailed HTML launcher code cannot import it directly. Never weaken the file permissions, expose the directory to a browser, give an untrusted launcher root, or trust an app ID supplied by the UI as authentication.

```js
// Inside a trusted TV-local integration component, not a browser page.
const provider = require('./bridge.js').mediaProvider(
    '/media/developer/temp/io.github.comicox.webzy-config'
);
const snapshot = provider.snapshot();
if (snapshot.returnValue) {
    // Draw snapshot.continueWatching and snapshot.recentlyAdded.
    // Retain snapshot.scope with the currently displayed cards.
}
```

The host controls how to deliver the sanitized data to its own authorized launcher UI. If using a local service or socket, authenticate the actual caller or use a short-lived capability issued explicitly to that launcher, enforce bounds, and bind locally. Do not expose this provider to a LAN listener, arbitrary browser origins or unrelated webOS applications. Webzy's existing loopback helper only accepts the private session capability supplied to Webzy Bar; do not extract, share or reuse that capability. No third-party launcher server or automatic authorization mechanism is installed by Webzy.

## Methods

- `protocol`: numeric `1`; check compatibility before using the adapter.
- `snapshot()`: returns `{returnValue, scope, updated, continueWatching, recentlyAdded}`. Each row has up to 50 cards: `id` (Plex numeric rating key or `e-` followed by the Emby item ID; treat as opaque), `type`, `title`, `showTitle`, `year`, `duration`, `offset`, `addedAt`, `artwork`. `duration` and `offset` are milliseconds; clamp progress to `[0,1]`, treating zero duration as no progress. `scope` and artwork keys are opaque. An unavailable snapshot may have empty rows and scope. No token, server URL or direct media URL is returned.
- `artwork(scope, key)`: returns `{returnValue, image, mime}` on success, where `image` is a binary Node Buffer and `mime` is JPEG, PNG or WebP. Use only a key from the current snapshot. Recheck scope on every request. Missing artwork may be retried with bounded delays; the provider never fetches a network image or accepts a filesystem path. A host exposing images to a UI should use single-image short-lived capabilities, not public paths or data from private storage.
- `open(scope, id)`: queues one validated media selection and returns `{returnValue, requestId}` or an error. On success the trusted launcher should launch `io.github.comicox.webzy` via its normal authorized webOS application launch mechanism; Webzy consumes the expiring command when ready, validates the scope and actual local media item, and opens normal Details. A queued command is not proof of playback or authorization. Do not retry repeatedly or overwrite a pending command. Opening a media card does not automatically play it.

Refresh the snapshot whenever the launcher opens. Discard old cards when the scope changes or Webzy reports no current snapshot. Treat `returnValue:false` as unavailable and show an empty state; do not surface raw filesystem exceptions. Titles and artwork are personal data; expose them only to the owner's approved UI. The adapter exposes no management, tuner, remote-key or arbitrary file actions. This is a local integration contract for developers, not a Glasshouse API change or proof of interoperability with an external launcher.
