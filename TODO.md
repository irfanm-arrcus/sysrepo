# Yang-Push NG — Implementation TODO

Branch: `irfan/yang-push-ng`

## Objective

Get sysrepo to send out YANG-Push notifications (`push-update`, `push-change-update`) that comply
with the augment modules in `yang-push-modules/`:

- **`ietf-yp-observation@2025-12-24.yang`** — adds `timestamp` + `point-in-time` to every
  `push-update` and `push-change-update` notification (always emitted when module is installed).
- **`ietf-yp-notification@2025-12-24.yang`** — adds a configurable notification envelope
  (`event-time`, `hostname`, `sequence-number`, `contents`) around every notification when
  `enable-notification-envelope` is set to `true` under `/sn:subscriptions`.

---

## Steps

### [x] 1. Git setup
- [x] Checkout `irfan/yang-push-ng` from `devel`
- [x] Commit `yang-push-modules/` directory

### [ ] 2. Install YANG modules
Install via `sysrepoctl` in dependency order:
```bash
YP=yang-push-modules
sysrepoctl -i $YP/ietf-system-capabilities@2022-02-17.yang
sysrepoctl -i $YP/ietf-notification-capabilities@2022-02-17.yang
sysrepoctl -i $YP/ietf-yp-observation@2025-12-24.yang
sysrepoctl -i $YP/ietf-yp-notification@2025-12-24.yang
sysrepoctl -i $YP/test-yang-push.yang
```
Feature to enable for `ietf-yp-notification`: `hostname-sequence-number`

### [ ] 3. Add `seq_number` to `struct srsn_sub`
- File: `src/utils/sn_common.h`
- Add `uint32_t seq_number;` after `sent_count` atomic field
- Initialize to `0` in `srsn_sub_new()` in `sn_common.c`
- Increment (wrap at UINT32_MAX → 0) in the envelope builder

### [ ] 4. `ietf-yp-observation` — periodic `push-update`
- File: `src/utils/sn_yang_push.c`, fn `srsn_yp_ntf_update_send()`
- After `datastore-contents` is set, guard with `ly_ctx_get_module_implemented(ly_ctx, "ietf-yp-observation")`
- Attach augmented nodes:
  - `ietf-yp-observation:timestamp` = current `ts` as `yang:date-and-time`
  - `ietf-yp-observation:point-in-time` = `current-accounting`

### [ ] 5. `ietf-yp-observation` — sync-on-start `push-update`
- `srsn_yp_ntf_update_send()` needs a new `enum srsn_yp_pit` parameter (or a boolean
  `is_initial`) so the sync-on-start call emits `point-in-time = initial-state`
- Call sites: `subscribed_notifications.c` line ~414 (sync_on_start), line ~476 (resync)

### [ ] 6. `ietf-yp-observation` — on-change `push-change-update`
- File: `src/utils/sn_yang_push.c`, in the change-accumulation callback where
  `push-change-update` nodes are assembled (~line 537)
- Attach `ietf-yp-observation:timestamp` = change event time
- Attach `ietf-yp-observation:point-in-time` = `state-changed`

### [ ] 7. New source: `sn_yp_notification.c` / `sn_yp_notification.h`
Create `src/utils/sn_yp_notification.{c,h}` with:

**`srsn_ntf_envelope_enabled(sr_conn_ctx_t *conn) → int`**
- Reads `/ietf-subscribed-notifications:subscriptions/ietf-yp-notification:enable-notification-envelope`
- Returns 1=enabled, 0=disabled, -1=module not installed / error

**`srsn_ntf_build_envelope(struct srsn_sub *sub, const struct timespec *ts, const struct lyd_node *ly_ntf, struct lyd_node **ly_env) → sr_error_info_t *`**
- Locate `sx:structure envelope` ext instance via `lysc_ext_find_extension()` / `lys_find_ext_instance()`
- `lyd_new_ext_path()` to instantiate the envelope root
- Set `event-time` (formatted `yang:date-and-time`)
- Check `hostname-sequence-number` feature → set `hostname` from `gethostname()`
- Increment `sub->seq_number` (0 wrap), set `sequence-number`
- `lyd_new_any()` for `contents` with duplicate of `ly_ntf`

**`srsn_yp_notification_change_cb()`**
- SR module-change callback for `enable-notification-envelope` leaf
- On change: send `subscription-terminated` to all active subscriptions → terminate them

### [ ] 8. Wire envelope into `srsn_ntf_send()`
- File: `src/utils/sn_common.c`, fn `srsn_ntf_send()` (~line 1150)
- After existing timestamp write: call `srsn_ntf_envelope_enabled()`
- If enabled: call `srsn_ntf_build_envelope()` and serialise envelope node instead of `ly_ntf`
- Free envelope after serialisation

### [ ] 9. Register envelope config-change callback
- In `srsn_subscribe_*` path or a new `srsn_yp_notification_init()`:
  ```c
  sr_module_change_subscribe(sess,
    "ietf-subscribed-notifications",
    "/ietf-subscribed-notifications:subscriptions"
      "/ietf-yp-notification:enable-notification-envelope",
    srsn_yp_notification_change_cb, NULL,
    0, SR_SUBSCR_DEFAULT, &sub);
  ```

### [ ] 10. `CMakeLists.txt` — add new source
- Add `src/utils/sn_yp_notification.c` to the `sysrepo` library source list (near line 273)

### [ ] 11. Unit tests
Create `tests/test_yang_push_ng.c`:
- **T1** — periodic `push-update` has `ietf-yp-observation:timestamp` + `point-in-time=current-accounting`
- **T2** — sync-on-start `push-update` has `point-in-time=initial-state`
- **T3** — resync `push-update` has `point-in-time=initial-state`
- **T4** — on-change `push-change-update` has `point-in-time=state-changed`
- **T5** — envelope disabled: plain notification is received unchanged
- **T6** — envelope enabled: received message is `sx:structure envelope` with correct
  `event-time`, `hostname`, monotonically-incrementing `sequence-number`, original notification in `contents`
- **T7** — toggling `enable-notification-envelope` terminates all active subscriptions

### [ ] 12. Build & validate
```bash
cmake --build build/ -j$(nproc)
ctest --test-dir build/ -R yang_push_ng -V
```

---

## Decisions

| Question | Decision |
|---|---|
| `ietf-yp-observation` fields emitted when? | Always when module is installed (no extra flag) |
| Envelope toggle scope | Global only (per YANG spec) |
| Sequence number | Per `srsn_sub` (better gap detection per subscriber) |
| `hostname-sequence-number` feature | Enabled |

---

## Key Files

| File | Role |
|---|---|
| `src/utils/sn_yang_push.c` | `srsn_yp_ntf_update_send()`, change accumulation |
| `src/utils/sn_common.c` | `srsn_ntf_send()` — serialise + write to pipe |
| `src/utils/sn_common.h` | `struct srsn_sub` |
| `src/utils/subscribed_notifications.c` | Subscribe/resync call sites |
| `src/utils/sn_yp_notification.c` | NEW — envelope builder + change callback |
| `yang-push-modules/ietf-yp-observation@2025-12-24.yang` | Observation augments |
| `yang-push-modules/ietf-yp-notification@2025-12-24.yang` | Envelope structure + config |
| `tests/test_yang_push_ng.c` | NEW — unit tests |
