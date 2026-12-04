# Watch Together

Webzy uses Open Watch Party. Everyone needs a compatible client, the same trusted relay and access to a matching movie or episode through their own Plex or Emby account. Plex and Emby users can share the same room and relay. Emby-only profiles are supported.

## Configure a relay

Open Settings → Watch Together → Watch Together relay. Enter the host, for example `relay.example.com`. You can also enter an HTTPS address or an existing `wss://` endpoint. Webzy adds `wss://` and `/v1/ws` if needed. Ports and deployment paths are supported.

The current address is selected when the editor opens. Type or paste to replace it, then Save. On desktop, Ctrl+A selects the address and the Interface → On-screen keyboard setting controls the virtual keyboard. On TV, use the QWERTY keyboard or Green to save. Back or Cancel discards changes. Clear and Save disables the feature. Leave any active room before changing the relay.

Only secure relay addresses are accepted; do not include credentials, query strings or fragments.

## Host or join

Open Watch Together from the drawer. Create a room and share its six-symbol code, or enter a friend's code to join. Choose a matching movie or episode through your own library. Blue/F4/W opens room controls during playback.

Rooms use Direct Play. Cross-provider matches use shared catalog IDs (or series IDs and episode numbers) and the existing duration matching rules. Different cuts may require manual confirmation. Server burn-in, multipart playback, autoplay and other standalone-only features are not available. The relay receives shared media identifiers and room metadata, not access tokens or authenticated playback URLs.

## Source builds

The first interactive build asks for a full secure relay URL (`wss://relay.example.com/v1/ws`). Leave it empty to disable Watch Together by default. The answer is stored in `${XDG_CONFIG_HOME:-$HOME/.config}/webzy/party-relay`; `WEBZY_PARTY_RELAY` overrides it (empty disables). Published releases start without a relay. The application setting takes precedence over the build default.


The experimental Windows build uses Winsock with the existing verified OpenSSL WebSocket transport and the same room protocol. Configure the relay through the existing Watch Together settings (or `WEBZY_PARTY_RELAY`). No relay protocol or matching changes are required; real Windows/Wine connectivity and cross-client playback still need acceptance.

The TLS transport uses OpenSSL verification parameters supported by both 3.x and 4.x. Certificate chain verification remains mandatory; DNS names use hostname verification and SNI, while IP literals use IP subject alternative name verification without SNI. Identity or SNI setup failure aborts the connection.
