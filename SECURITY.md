# Security policy

Security fixes target the current development branch and latest supported release.

Please report suspected vulnerabilities privately through GitHub private vulnerability reporting if enabled. Do not post Plex tokens, private relay credentials, personal server addresses, or unredacted logs in public issues. Redact URLs, query parameters and identifying media metadata before sharing diagnostics.

Webzy stores account credentials locally and uses HTTPS/WSS with certificate validation. The updater uses HTTPS and verifies SHA-256 against manifests from the official repository. These hashes are not independent signatures; protect repository and release credentials. Installation requires user confirmation. Do not use unofficial release manifests or grant extra privileges to make updates work.

Rooted-TV deployment requires trusted local SSH access; it is intended for development and does not require exposing SSH to the internet.
