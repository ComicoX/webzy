# Watch Together

Webzy implements Open Watch Party. All participants need compatible clients, the same trusted relay infrastructure, and access to matching media through their own Plex account.

## Configure a relay

On the first interactive desktop or webOS source build, enter a secure relay address such as `wss://relay.example/v1/ws`. Leave the prompt empty to disable Watch Together. The build preference is stored in `${XDG_CONFIG_HOME:-$HOME/.config}/webzy/party-relay`. For automation, set `WEBZY_PARTY_RELAY` explicitly (an empty value disables it). Unattended builds without a saved address disable Watch Together.

Published release builds set an empty default relay. Configure a trusted relay in the application to enable the feature.

In the application, open Settings → Watch Together relay to change or clear the address. The saved application setting takes precedence over the build default. On desktop, type or paste the URL, then press Enter to save. On TV, use the on-screen keyboard and Save (or Green). Leave any active room before changing it. The home entry is hidden if no relay is configured.

Create a room and share the six-symbol code, displayed with a hyphen. The code sent over the protocol is unchanged. Browse your libraries to choose a movie or episode. Participants resolve the shared media descriptor against their own library; the relay does not receive Plex access tokens or media URLs. Other participants and the relay can see shared media identifiers and room metadata.
