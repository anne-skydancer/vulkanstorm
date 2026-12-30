<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Tracing avatar arrival on vkstorm-devel

The viewer leaves `AvatarArrivalTrace` off by default. Enable it before logging
in and leave the setting unchanged for the visit. The log contains avatar and
object UUIDs, region IDs and simulator addresses. Keep it private.

1. With the viewer closed, open `user_settings/logcontrol-dev.xml` in the viewer
   profile. On Windows the folder is `%APPDATA%\Vulkanstorm_x64\user_settings`.
   If the file is absent, copy `app_settings/logcontrol.xml` from the viewer
   into that folder as `logcontrol-dev.xml`. Keep any existing custom settings.
2. In the `DEBUG` map under `settings`, add the following entry to the `tags`
   array, outside any XML comments. Leave the default level at `INFO`.

   ```xml
   <string>AvatarArrivalTrace</string>
   ```

3. Enter the affected region. Stay for at least three minutes to include the
   120-second interest check if it runs. Filter `logs/Vulkanstorm.log` for
   `AvatarArrivalTrace`. Remove the entry or the file created for this run
   before the next launch.

## Following a missing avatar

Use `sequence` for order across event types and `visit` for region changes.
Match `ip`, `port` and `local` together. Neighbouring simulators can reuse
the same number. Zero means unavailable for an unknown address or local ID.

* `unknown_local` records a lookup with no UUID. A later `avatar_mapping`,
  `object_mapping` or `kill` can cite it by `miss_sequence`. This links the
  same table key. A terse packet alone cannot identify its original owner.
* `missing_object` means a UUID was available but the update had no live
  object to process. `cache_recovery` compares the incoming `input_uuid`
  with the recovered object's `uuid` and the table's `mapped` UUID.
* Compare `previous` on assignments and removals. Join `avatar_removal` to
  the assignment by `index` and `local`, since the avatar may already have
  changed regions. A mismatch leaves the other object's mapping intact.
* Follow `cached_avatar` through `full_avatar` or `rejected_avatar`. For an
  `appearance` arriving early, look for `early_appearance` and the next
  `accepted_appearance` or `rejected_appearance`. Acceptance tracks remote
  wearers. Check `parent_mapped` on orphans and `reunited` for live children.
* Compare each `wearer` row with its `snapshot` summary. An outfit is current
  only when `appearance=1`. Point zero is provisional. `interest_reset`
  records the existing reset call and the wearer that prompted it.

Per visit, the trace records up to 2,048 events of each type and seven
snapshots at least 30 seconds apart. Each snapshot covers at most 256 live
wearers and 2,048 named tasks. Check `limit_reached`, `avatars_truncated`
and `roots_truncated` before drawing conclusions from missing records.
Enabling detailed logging adds work and can change arrival timing.
