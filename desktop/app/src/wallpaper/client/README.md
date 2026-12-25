# Native controller wallpaper previews

Link `aurora_native_wallpaper_client` and give `PreviewClient` the Aurora application-data directory and the absolute path to bundled `AuroraStream`. The runtime path only locates the profile for StreamIdentity. PreviewClient performs asynchronous HTTPS in the main application. The data directory is the private per-user Aurora profile used by desktop preferences. The platform supplies the JPEG image plugin.

The cache stays under `Aurora/Wallpapers`. The filename is the uppercase SHA-256 of the UTF-8 device ID plus the `.jpg` extension. For a merged tailnet device the hash input is `tailnet:{owner}:{localId}:{device.id}`, even when using its LAN route. Use the ID from the merged discovery catalog and its authenticated network snapshot. The GameStream host UUID selects the Moonlight certificate pin. Use `existingPreviewPath` to look up an existing bounded cache entry without fetching.

Call `setContext(epoch, enabled)` synchronously on the coordinator's Qt thread when the account or route context changes. Advance the epoch when the account, provider, catalog or trust changes. Capture the returned authorization before preparing a route and supply it to `start` along with the device and snapshot used to prepare that route. The caller revalidates the exact endpoint and host identity and supplies a route with a saved Moonlight certificate pin. For an embedded endpoint, retain the relay lease with a same-thread lifetime token through completion. Changing context invalidates the authorization. Cancellation or lease revocation suppresses a queued request or aborts an active reply.

A fetch uses one supplied route. To preserve LAN preference, prepare that route first and consider a fresh authorized tailnet attempt after `Unavailable` or `TimedOut`. The client accepts one request at a time. A zero return from `start` means the request was rejected before launch. Only `Updated` calls for reloading the preview. `Unchanged` preserves the cache entry and its modification time.

Each GET to /aurora-wallpaper uses the saved controller certificate and key and checks the peer certificate against the saved SHA-256 pin before sending HTTP data. Proxies and redirects are disabled. The total deadline is five seconds, including a 3.5-second network timeout. For an existing bounded entry, cachedRevision(directory, path) returns the full lowercase SHA-256 hex digest. The shared protocol expects uppercase hex on the wire and an empty revision on a miss. HTTP 204 requires a matching local revision. HTTP 200 requires an image/jpeg body of at most 512 KiB with both dimensions at most 960 pixels. The client checks dimensions before decoding and publishes validated bytes via a same-directory atomic replacement. The cache rejects links and non-file destinations. A failed replacement preserves the prior entry.

The desktop schedules one route or fetch at a time, checking the oldest deadline first. Discovery supplies an optional 8-byte SHA-256 prefix. Matching cached images need no network request. A changed prefix bypasses the retry deadline. Unpaired hosts do not consume a deadline. First images have priority and can retry after 15 seconds when a revision is available. Legacy refreshes with a cached image keep the 120-second interval. Hidden windows and active streams defer routine downloads. After playback authorization, the selected peer may fetch its first missing preview asynchronously on the verified route. The session grant supplies the host pin if the player has not written it yet. A conflicting stored pin rejects the request. The transfer is cancelled when the playback attempt ends. A direct GameStream route uses base port 48989 and HTTPS port 48984. An embedded route uses 127.0.0.1 and the leased GameStream base port minus five for HTTPS.

The preview path never pairs or renews a client grant. A saved host pin alone cannot authorize a client whose temporary tailnet grant expired or was cleared by a host restart. The normal authenticated connection flow must renew that grant.

## Offline tests

```sh
cmake -S desktop/app/src/wallpaper/client -B build/wallpaper-client -DCMAKE_BUILD_TYPE=Release
cmake --build build/wallpaper-client --config Release
ctest --test-dir build/wallpaper-client -C Release --output-on-failure
```

The fixtures use a loopback TLS server and temporary portable profiles on Windows and macOS. The direct fixture skips when it cannot bind 48984. Other fixtures use ephemeral ports. They cover client identity, pin mismatch, legacy filenames and revisions, conditional responses, protocol bounds, atomic write failures, context and lease revocation, and deadlines.
