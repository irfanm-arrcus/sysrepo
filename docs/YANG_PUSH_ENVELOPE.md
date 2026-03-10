# YANG-Push Notification Envelope

This document describes the `ietf-yp-notification` envelope feature and the
`ietf-yp-observation` observation-timestamp augments as implemented in sysrepo.

## Table of Contents

1. [Overview](#overview)
2. [YANG Modules](#yang-modules)
   - [ietf-yp-observation](#ietf-yp-observation)
   - [ietf-yp-notification](#ietf-yp-notification)
3. [Wire Protocol](#wire-protocol)
   - [Pipe message format](#pipe-message-format)
   - [Message types](#message-types)
4. [API](#api)
   - [Envelope management](#envelope-management)
   - [Internal API](#internal-api)
5. [Module Installation](#module-installation)
6. [Configuration](#configuration)
7. [Wire Format Examples](#wire-format-examples)
   - [Periodic push-update without envelope](#periodic-push-update-without-envelope)
   - [Periodic push-update with envelope](#periodic-push-update-with-envelope)
   - [On-change push-change-update without envelope](#on-change-push-change-update-without-envelope)
8. [How to Use](#how-to-use)
   - [Programmatic enablement](#programmatic-enablement)
   - [Config-driven enablement via srsn_yp_ntf_init](#config-driven-enablement-via-srsn_yp_ntf_init)
9. [Implementation Notes](#implementation-notes)

---

## Overview

The YANG-Push notification envelope feature adds two complementary extensions
on top of the RFC 8641 (`ietf-yang-push`) notification stream:

| Feature | YANG module | What it adds |
|---------|-------------|--------------|
| Observation timestamps | `ietf-yp-observation` | `timestamp` and `point-in-time` leaves augmented on every `push-update` and `push-change-update` notification |
| Notification envelope | `ietf-yp-notification` | Wraps the notification in an `sx:structure envelope` that carries `event-time`, `sequence-number`, and `hostname` (optional) in addition to the original notification payload |

The two features are independent: observation timestamps are always populated
when `ietf-yp-observation` is installed; the envelope is opt-in and controlled
either programmatically or via YANG configuration.

---

## YANG Modules

### ietf-yp-observation

```
Namespace : urn:ietf:params:xml:ns:yang:ietf-yp-observation
Revision  : 2025-12-24
File      : yang-push-modules/ietf-yp-observation@2025-12-24.yang
```

Augments two existing `ietf-yang-push` notifications with the grouping
`yang-push-observation`:

```
augment /yp:push-update
augment /yp:push-change-update
```

The grouping adds:

| Leaf | Type | Description |
|------|------|-------------|
| `timestamp` | `yang:date-and-time` | Time when the metrics/state were _observed_ (may differ from the time the notification was sent) |
| `point-in-time` | enumeration | `current-accounting` (periodic), `initial-state` (on-change sync-on-start), or `state-changed` (on-change after initial sync) |

For **periodic** subscriptions `point-in-time` is `current-accounting` and
`timestamp` matches the pipe message timestamp.

For **on-change** subscriptions `point-in-time` is `initial-state` (for the
sync-on-start snapshot) or `state-changed` (for subsequent changes).  The
observation `timestamp` records when the _state change_ was detected, which
may be earlier than when sysrepo writes the notification to the pipe.

The module also augments `/sysc:system-capabilities/notc:subscription-capabilities`
with a capability leaf `yang-push-observation-time-supported`.

### ietf-yp-notification

```
Namespace : urn:ietf:params:xml:ns:yang:ietf-yp-notification
Revision  : 2025-12-24
File      : yang-push-modules/ietf-yp-notification@2025-12-24.yang
Feature   : hostname-sequence-number
```

Defines an `sx:structure envelope` (via RFC 8791 `ietf-yang-structure-ext`)
with the following leaves:

| Leaf | Mandatory | Feature | Description |
|------|-----------|---------|-------------|
| `event-time` | yes | — | RFC 3339 timestamp of when the notification was generated |
| `hostname` | no | `hostname-sequence-number` | Hostname of the publishing node (from `gethostname()`) |
| `sequence-number` | no | `hostname-sequence-number` | Per-process global monotonically increasing counter; starts at 1, wraps to 0 at `2^32-1`, then continues at 1 |
| `contents` | — | — | `anydata` — the serialised yang-push notification XML |

The module also augments `/sn:subscriptions` with:

```
leaf enable-notification-envelope  { type boolean; default false; }
```

This leaf can be used to enable the envelope for all active subscriptions via
YANG configuration (requires `srsn_yp_ntf_init` to be called at startup).

---

## Wire Protocol

### Pipe message format

Every notification written to the subscription file descriptor follows this
binary layout:

```
Offset  Size   Field
------  ----   -----
0       1      type (uint8_t)
1       16     timestamp (struct timespec: tv_sec + tv_nsec, each 8 bytes)
17      4      size (uint32_t, little-endian on the host)
21      size   payload
```

### Message types

| Value | Constant | Payload encoding | Description |
|-------|----------|-----------------|-------------|
| `0`   | `SRSN_PIPE_TYPE_NOTIF` | LYB | Standard yang-push notification (RFC 8641 format) |
| `1`   | `SRSN_PIPE_TYPE_ENVELOPE` | XML | `ietf-yp-notification:envelope` structure serialised as XML |

`srsn_read_notif()` transparently handles both types.  When type is
`SRSN_PIPE_TYPE_ENVELOPE` it parses the XML payload with
`lyd_parse_data_mem(..., LYD_XML, ..., LYD_VALIDATE_PRESENT, ...)` and returns
the parsed `envelope` node as `*notif`.

---

## API

### Envelope management

Declared in `src/utils/sn_yp_notification.h`, exported from `libsysrepo`.

```c
/* Return non-zero if the envelope is currently enabled. */
int srsn_yp_ntf_envelope_enabled(void);

/* Directly set the enabled state (e.g., from tests or custom initialisation). */
void srsn_yp_ntf_set_envelope_enabled(int enabled);

/*
 * Initialise envelope management:
 *   - reads the initial value of enable-notification-envelope from running DS
 *   - subscribes to future changes of that leaf
 *
 * No-op if ietf-yp-notification module is not installed.
 * Must be called once after sr_connect().
 */
sr_error_info_t *srsn_yp_ntf_init(sr_conn_ctx_t *conn);

/* Unsubscribe change callback and stop the internal session. */
void srsn_yp_ntf_destroy(void);
```

### Internal API

```c
/*
 * Build an ietf-yp-notification:envelope wrapping ly_ntf.
 *
 *   Uses a per-process global sequence counter (1 to 2^32-1, wraps to 0).
 *   event-time is set from ts.
 *   hostname is set from system gethostname().
 *   contents is the XML-serialised ly_ntf.
 *
 * Caller must free *ly_env with lyd_free_all().
 */
sr_error_info_t *srsn_yp_ntf_build_envelope(struct srsn_sub *sub,
        const struct timespec *ts, const struct lyd_node *ly_ntf,
        struct lyd_node **ly_env);
```

`srsn_ntf_send()` in `sn_common.c` calls `srsn_yp_ntf_envelope_enabled()` at
send time and branches:

- **envelope enabled** → calls `srsn_yp_ntf_build_envelope()`, serialises the
  result as XML, sets type byte `1`.
- **envelope disabled** → serialises `ly_ntf` as LYB, sets type byte `0`.

---

## Module Installation

The following YANG modules must be installed for the envelope feature.
Install them with `sr_install_modules()` (or `sysrepoctl -i`) providing the
`yang-push-modules/` directory as the search path.

```
ietf-subscribed-notifications@2019-09-09  features: replay
ietf-yang-push@2019-09-09                 features: on-change
ietf-system-capabilities@2022-02-17
ietf-notification-capabilities@2022-02-17
ietf-yp-observation@2025-12-24
ietf-yp-notification@2025-12-24           features: hostname-sequence-number
```

`ietf-subscribed-notifications` auto-installs `ietf-interfaces`,
`ietf-ip`, and `ietf-network-instance` as dependencies from the search path.

---

## Configuration

When `ietf-yp-notification` is installed and `srsn_yp_ntf_init()` has been
called, the envelope can be enabled via the YANG datastore:

```xml
<subscriptions xmlns="urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications">
  <enable-notification-envelope
      xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">true
  </enable-notification-envelope>
</subscriptions>
```

Or programmatically (bypasses config, useful in tests):

```c
srsn_yp_ntf_set_envelope_enabled(1);
```

---

## Wire Format Examples

Namespaces used in examples:

| Prefix | URI |
|--------|-----|
| `yp`   | `urn:ietf:params:xml:ns:yang:ietf-yang-push` |
| `if`   | `urn:ietf:params:xml:ns:yang:ietf-interfaces` |
| `iypo` | `urn:ietf:params:xml:ns:yang:ietf-yp-observation` |
| `iypn` | `urn:ietf:params:xml:ns:yang:ietf-yp-notification` |

### Periodic push-update without envelope

Type byte `0` (LYB on the wire; shown here as the parsed XML):

```xml
<push-update xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-push">
  <id>1</id>
  <datastore-contents>
    <interfaces xmlns="urn:ietf:params:xml:ns:yang:ietf-interfaces">
      <interface>
        <name>eth0</name>
        <type xmlns:ianaift="urn:ietf:params:xml:ns:yang:iana-if-type">
          ianaift:ethernetCsmacd
        </type>
      </interface>
    </interfaces>
  </datastore-contents>
  <timestamp xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    2026-01-15T10:30:00.123456789+00:00
  </timestamp>
  <point-in-time xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    current-accounting
  </point-in-time>
</push-update>
```

### Periodic push-update with envelope

Type byte `1` (XML on the wire):

```xml
<envelope xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">
  <event-time>2026-01-15T10:30:00.123456789+00:00</event-time>
  <sequence-number>1</sequence-number>
  <contents>
    <push-update xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-push">
      <id>1</id>
      <datastore-contents>
        <interfaces xmlns="urn:ietf:params:xml:ns:yang:ietf-interfaces">
          <interface>
            <name>eth0</name>
            <type xmlns:ianaift="urn:ietf:params:xml:ns:yang:iana-if-type">
              ianaift:ethernetCsmacd
            </type>
          </interface>
        </interfaces>
      </datastore-contents>
      <timestamp xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
        2026-01-15T10:30:00.123456789+00:00
      </timestamp>
      <point-in-time xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
        current-accounting
      </point-in-time>
    </push-update>
  </contents>
</envelope>
```

Note: `event-time` equals the pipe `struct timespec` timestamp.  For periodic
subscriptions `ietf-yp-observation:timestamp` (inside the push-update) also
equals `event-time`.  For on-change notifications the observation timestamp
reflects when the state change was _detected_ and may be slightly earlier.

### On-change push-change-update without envelope

```xml
<push-change-update xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-push">
  <id>2</id>
  <datastore-changes>
    <yang-patch>
      <patch-id>patch-1</patch-id>
      <edit>
        <edit-id>edit-1</edit-id>
        <operation>create</operation>
        <target>/ietf-interfaces:interfaces/interface[name='eth0']</target>
        <value>
          <interface xmlns="urn:ietf:params:xml:ns:yang:ietf-interfaces">
            <name>eth0</name>
            <type xmlns:ianaift="urn:ietf:params:xml:ns:yang:iana-if-type">
              ianaift:ethernetCsmacd
            </type>
            <enabled>true</enabled>
          </interface>
        </value>
      </edit>
    </yang-patch>
  </datastore-changes>
  <timestamp xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    2026-01-15T10:30:01.000000001+00:00
  </timestamp>
  <point-in-time xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    state-changed
  </point-in-time>
</push-change-update>
```

---

## How to Use

### Programmatic enablement

Suitable for testing or embedded applications that do not use the YANG
datastore for envelope control:

```c
#include "sn_yp_notification.h"

/* After sr_connect() and sr_install_modules(). */

/* Enable the envelope for all future notifications on any subscription. */
srsn_yp_ntf_set_envelope_enabled(1);

/* ... run subscriptions ... */

/* Disable before shutdown. */
srsn_yp_ntf_set_envelope_enabled(0);
```

On the consumer side, `srsn_read_notif()` automatically parses the envelope
when it detects type byte `1`.  The returned `*notif` is the parsed `envelope`
node.  To access the inner notification:

```c
struct lyd_node *envelope, *contents_node, *inner;
struct timespec ts;

srsn_read_notif(fd, ly_ctx, &ts, &envelope);

/* locate the anydata contents leaf */
lyd_find_path(envelope, "ietf-yp-notification:contents", 0, &contents_node);

/* the inner push-update / push-change-update tree */
inner = ((struct lyd_node_any *)contents_node)->child;

/* extract observation timestamp from inner node */
struct lyd_node *ts_node = NULL;
lyd_find_path(inner, "ietf-yp-observation:timestamp", 0, &ts_node);
const char *obs_ts = lyd_get_value(ts_node);   /* e.g. "2026-01-15T..." */

lyd_free_tree(envelope);
```

### Config-driven enablement via srsn_yp_ntf_init

For production use, subscribe to config changes so the envelope can be toggled
at runtime without a restart:

```c
sr_conn_ctx_t *conn;
sr_connect(0, &conn);

/* install modules … */

/* Initialise envelope management — reads current config and subscribes. */
sr_error_info_t *err = srsn_yp_ntf_init(conn);
if (err) { /* handle */ }

/* … application main loop … */

/* On shutdown: */
srsn_yp_ntf_destroy();
sr_disconnect(conn);
```

A NETCONF client can then enable the envelope via:

```
<edit-config>
  <target><running/></target>
  <config>
    <subscriptions xmlns="urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications">
      <enable-notification-envelope
          xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">true
      </enable-notification-envelope>
    </subscriptions>
  </config>
</edit-config>
```

`srsn_yp_ntf_init()` is a no-op when `ietf-yp-notification` is not installed,
so it is safe to call unconditionally.

---

## Implementation Notes

### Atomic enable flag

`g_yp_envelope_enabled` is an `ATOMIC_T` (see `compat.h`).
`srsn_ntf_send()` reads it with `ATOMIC_LOAD_RELAXED` on the hot send path,
so enabling or disabling the envelope takes effect on the _next_ sent
notification without any locking.

### Sequence number

`sub->seq_number` starts at `0` and is incremented to `1` before being
embedded in the first envelope.  It is per-subscription, not global.
The counter wraps through `0` at `UINT32_MAX` per the YANG model.
The counter is only incremented when `srsn_yp_ntf_build_envelope()` is called,
i.e., only when the envelope is enabled.

### envelope is an sx:structure, not a notification

`ietf-yp-notification:envelope` is defined with `sx:structure` (RFC 8791),
not `notification`.  libyang parses it as data using `lyd_parse_data_mem()` —
**not** `lyd_parse_op()`.  This means there is no enclosing `<notification>`
NETCONF wrapper.

### contents anydata field

The `contents` leaf is `anydata`.  `srsn_yp_ntf_build_envelope()` serialises
`ly_ntf` to an XML string and passes it as the anydata value.
When `lyd_parse_data_mem()` parses the envelope, the anydata value is
re-parsed as a data tree, so `((struct lyd_node_any *)contents_node)->child`
points to the first child of the inner push-update (not a raw string).

### Search paths

When installing the modules the search path must include both
`modules/subscribed_notifications` (for `ietf-interfaces`, `ietf-ip`,
`ietf-network-instance`) and `yang-push-modules` (for the observation /
notification modules and their dependencies).  The sysrepo test helper macro
`YP_SEARCH_DIRS` concatenates these two paths with a colon separator.
