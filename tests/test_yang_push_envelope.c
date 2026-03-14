/**
 * @file test_yang_push_envelope.c
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief Tests for ietf-yp-observation augments and ietf-yp-notification envelope.
 *
 * @copyright
 * Copyright (c) 2026 Arrcus, Inc.
 *
 * This source code is licensed under BSD 3-Clause License (the "License").
 * You may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://opensource.org/licenses/BSD-3-Clause
 */

#define _GNU_SOURCE

#include <errno.h>
#include <inttypes.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cmocka.h>
#include <libyang/libyang.h>

#include "common_types.h"
#include "shm_mod.h"
#include "sysrepo.h"
#include "tcommon.h"
#include "utils/subscribed_notifications.h"
#include "utils/sn_yp_notification.h"

/* Search dirs: subscribed_notifications base modules + new yang-push modules */
#define YP_SEARCH_DIRS \
    TESTS_SRC_DIR "/../modules/subscribed_notifications:" \
    TESTS_SRC_DIR "/../yang-push-modules"

/* Namespaces referenced in expected XML */
#define NS_YP     "urn:ietf:params:xml:ns:yang:ietf-yang-push"
#define NS_IF     "urn:ietf:params:xml:ns:yang:ietf-interfaces"
#define NS_IANAIF "urn:ietf:params:xml:ns:yang:iana-if-type"
#define NS_IYPO   "urn:ietf:params:xml:ns:yang:ietf-yp-observation"
#define NS_IYPN   "urn:ietf:params:xml:ns:yang:ietf-yp-notification"
#define NS_SN     "urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications"

struct state {
    sr_conn_ctx_t *conn;
    const struct ly_ctx *ly_ctx;
    sr_session_ctx_t *sess;
};

/* Group-level setup: install all modules once for the whole test binary */
static int
setup(void **state)
{
    struct state *st;
    int ret;
    const char *schema_paths[] = {
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-subscribed-notifications@2019-09-09.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-yang-push@2019-09-09.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-system-capabilities@2022-02-17.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-notification-capabilities@2022-02-17.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-yp-observation@2025-12-24.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-yp-notification@2025-12-24.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-interfaces@2018-02-20.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/iana-if-type@2014-05-08.yang",
        NULL
    };
    const char *sn_feats[]     = {"replay", NULL};
    const char *yp_feats[]     = {"on-change", NULL};
    const char *yp_ntf_feats[] = {"hostname-sequence-number", NULL};
    const char **features[]    = {
        sn_feats,
        yp_feats,
        NULL,          /* ietf-system-capabilities */
        NULL,          /* ietf-notification-capabilities */
        NULL,          /* ietf-yp-observation */
        yp_ntf_feats,
        NULL,          /* ietf-interfaces */
        NULL,          /* iana-if-type */
        NULL
    };

    st = calloc(1, sizeof *st);
    *state = st;

    srsn_yp_ntf_set_envelope_enabled(0);

    if (sr_connect(0, &st->conn)) {
        return 1;
    }

    if ((ret = sr_install_modules(st->conn, schema_paths, YP_SEARCH_DIRS, features))) {
        return 1;
    }

    st->ly_ctx = sr_acquire_context(st->conn);

    if (sr_session_start(st->conn, SR_DS_RUNNING, &st->sess)) {
        return 1;
    }

    return 0;
}

/* Group-level teardown: remove all modules once after all tests complete */
static int
teardown(void **state)
{
    struct state *st = (struct state *)*state;
    int ret = 0;

    srsn_yp_ntf_set_envelope_enabled(0);

    if (st->ly_ctx) {
        sr_release_context(st->conn);
    }

    if (st->conn) {
        /*
         * ietf-subscribed-notifications auto-installs ietf-ip and
         * ietf-network-instance as dependency modules; ietf-ip imports
         * ietf-interfaces, so both must be in the removal batch or
         * ietf-interfaces removal fails with "module has dependents".
         * Ordered most-dependent first (mirrors test_sub_notif.c).
         */
        const char *module_names[] = {
            "ietf-yp-notification",
            "ietf-yp-observation",
            "ietf-notification-capabilities",
            "ietf-system-capabilities",
            "ietf-yang-push",
            "ietf-subscribed-notifications",
            "ietf-network-instance",
            "ietf-ip",
            "iana-if-type",
            "ietf-interfaces",
            NULL
        };
        ret = sr_remove_modules(st->conn, module_names, 0);
        assert_int_equal(SR_ERR_OK, ret);
        sr_disconnect(st->conn);
    }

    free(st);
    return ret;
}

/* ------------------------------------------------------------------ helpers */

/**
 * Convert a struct timespec returned by srsn_read_notif into the
 * yang:date-and-time string stored as the observation/event-time timestamp.
 * Caller must free the returned string.
 */
static char *
ts_to_str(const struct timespec *ts)
{
    char *s = NULL;

    ly_time_ts2str(ts, &s);
    return s;
}

/**
 * Return the yang:date-and-time string of the ietf-yp-observation:timestamp leaf
 * already stored in @p notif.  The returned string is owned by @p notif's context
 * and must NOT be freed by the caller.
 */
static const char *
get_obs_ts(const struct lyd_node *notif)
{
    struct lyd_node *node = NULL;

    if (lyd_find_path(notif, "ietf-yp-observation:timestamp", 0, &node) != LY_SUCCESS) {
        return NULL;
    }
    return lyd_get_value(node);
}

/**
 * Assert that 'later' timespec is greater than or equal to 'earlier'.
 */
static void
assert_ts_later_or_equal(const struct timespec *later, const struct timespec *earlier)
{
    assert_true((later->tv_sec > earlier->tv_sec) ||
            ((later->tv_sec == earlier->tv_sec) && (later->tv_nsec >= earlier->tv_nsec)));
}

/**
 * Convert a yang:date-and-time string (observation timestamp) back to timespec.
 */
static struct timespec
obs_ts_to_ts(const char *s)
{
    struct timespec ts = {0};
    if (s) {
        ly_time_str2ts(s, &ts);
    }
    return ts;
}

/* TEST: periodic push-update carries ietf-yp-observation fields */
static void
test_observation_periodic(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif;
    int ret, fd;
    uint32_t sub_id;
    char *str = NULL, *exp = NULL;
    struct timespec ts, ots;
    const char *obs_ts_str;

    /* set some configuration data */
    ret = sr_set_item_str(st->sess,
            "/ietf-interfaces:interfaces/interface[name='eth0']/type",
            "iana-if-type:ethernetCsmacd", NULL, 0);
    assert_int_equal(ret, SR_ERR_OK);
    assert_int_equal(SR_ERR_OK, sr_apply_changes(st->sess, 0));

    /* periodic subscription at 200 ms */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 200, NULL, NULL, &fd, &sub_id));

    /* wait for the first push-update */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    lyd_print_mem(&str, notif, LYD_XML, 0);
    assert_non_null(str);

    /* observation timestamp is extracted from the notification node itself */
    obs_ts_str = get_obs_ts(notif);
    assert_non_null(obs_ts_str);
    
    /* 5. verify that event-time is later than or equal to observation timestamp */
    ots = obs_ts_to_ts(obs_ts_str);
    assert_ts_later_or_equal(&ts, &ots);

    ret = asprintf(&exp,
            "<push-update xmlns=\"" NS_YP "\">\n"
            "  <id>%" PRIu32 "</id>\n"
            "  <datastore-contents>\n"
            "    <interfaces xmlns=\"" NS_IF "\">\n"
            "      <interface>\n"
            "        <name>eth0</name>\n"
            "        <type xmlns:ianaift=\"" NS_IANAIF "\">ianaift:ethernetCsmacd</type>\n"
            "      </interface>\n"
            "    </interfaces>\n"
            "  </datastore-contents>\n"
            "  <timestamp xmlns=\"" NS_IYPO "\">%s</timestamp>\n"
            "  <point-in-time xmlns=\"" NS_IYPO "\">current-accounting</point-in-time>\n"
            "</push-update>\n",
            sub_id, get_obs_ts(notif));
    assert_int_not_equal(ret, -1);
    assert_string_equal(str, exp);

    /* JSON format check for push-update with point-in-time=current-accounting */
    {
        char *jstr = NULL, *jexp = NULL;
        lyd_print_mem(&jstr, notif, LYD_JSON, 0);
        assert_non_null(jstr);
        ret = asprintf(&jexp,
                "{\n"
                "  \"ietf-yang-push:push-update\": {\n"
                "    \"id\": %" PRIu32 ",\n"
                "    \"datastore-contents\": {\n"
                "      \"ietf-interfaces:interfaces\": {\n"
                "        \"interface\": [\n"
                "          {\n"
                "            \"name\": \"eth0\",\n"
                "            \"type\": \"iana-if-type:ethernetCsmacd\"\n"
                "          }\n"
                "        ]\n"
                "      }\n"
                "    },\n"
                "    \"ietf-yp-observation:timestamp\": \"%s\",\n"
                "    \"ietf-yp-observation:point-in-time\": \"current-accounting\"\n"
                "  }\n"
                "}\n",
                sub_id, get_obs_ts(notif));
        assert_int_not_equal(ret, -1);
        assert_string_equal(jstr, jexp);
        free(jstr);
        free(jexp);
    }

    free(str);
    free(exp);
    lyd_free_tree(notif);

    /* stop subscription and drain the subscription-terminated notification */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id,
            "ietf-subscribed-notifications:no-such-subscription"));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);

    /* clean up configuration data */
    sr_delete_item(st->sess, "/ietf-interfaces:interfaces", 0);
    sr_apply_changes(st->sess, 0);
}

/* TEST: on-change sync-on-start issues push-update with point-in-time=initial-state */
static void
test_observation_initial_state(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif;
    int ret, fd;
    uint32_t sub_id;
    char *str = NULL, *exp = NULL;
    struct timespec ts, ots;

    /* put data in before subscribing so the sync-on-start has content */
    ret = sr_set_item_str(st->sess,
            "/ietf-interfaces:interfaces/interface[name='eth0']/type",
            "iana-if-type:ethernetCsmacd", NULL, 0);
    assert_int_equal(ret, SR_ERR_OK);
    assert_int_equal(SR_ERR_OK, sr_apply_changes(st->sess, 0));

    /* on-change subscription with sync-on-start */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_on_change(st->sess, SR_DS_RUNNING, NULL, 0, 1, NULL, NULL, 0, NULL, &fd, &sub_id));

    /* wait for the initial push-update (sync-on-start) */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    lyd_print_mem(&str, notif, LYD_XML, 0);
    assert_non_null(str);

    assert_non_null(get_obs_ts(notif));
    
    /* 5. verify that event-time is later than or equal to observation timestamp */
    ots = obs_ts_to_ts(get_obs_ts(notif));
    assert_ts_later_or_equal(&ts, &ots);

    ret = asprintf(&exp,
            "<push-update xmlns=\"" NS_YP "\">\n"
            "  <id>%" PRIu32 "</id>\n"
            "  <datastore-contents>\n"
            "    <interfaces xmlns=\"" NS_IF "\">\n"
            "      <interface>\n"
            "        <name>eth0</name>\n"
            "        <type xmlns:ianaift=\"" NS_IANAIF "\">ianaift:ethernetCsmacd</type>\n"
            "      </interface>\n"
            "    </interfaces>\n"
            "  </datastore-contents>\n"
            "  <timestamp xmlns=\"" NS_IYPO "\">%s</timestamp>\n"
            "  <point-in-time xmlns=\"" NS_IYPO "\">initial-state</point-in-time>\n"
            "</push-update>\n",
            sub_id, get_obs_ts(notif));
    assert_int_not_equal(ret, -1);
    assert_string_equal(str, exp);

    free(str);
    free(exp);
    lyd_free_tree(notif);

    /* stop subscription and drain terminated notification */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id,
            "ietf-subscribed-notifications:no-such-subscription"));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);

    /* clean up */
    sr_delete_item(st->sess, "/ietf-interfaces:interfaces", 0);
    sr_apply_changes(st->sess, 0);
}

/* TEST: on-change push-change-update carries point-in-time=state-changed */
static void
test_observation_on_change(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif;
    int ret, fd;
    uint32_t sub_id;
    char *str = NULL, *exp = NULL;
    struct timespec ts, ots;

    /* on-change subscription, no sync-on-start */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_on_change(st->sess, SR_DS_RUNNING, NULL, 0, 0, NULL, NULL, 0, NULL, &fd, &sub_id));

    /* trigger a data change */
    ret = sr_set_item_str(st->sess,
            "/ietf-interfaces:interfaces/interface[name='eth0']/type",
            "iana-if-type:ethernetCsmacd", NULL, 0);
    assert_int_equal(ret, SR_ERR_OK);
    assert_int_equal(SR_ERR_OK, sr_apply_changes(st->sess, 0));

    /* wait for the push-change-update */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    lyd_print_mem(&str, notif, LYD_XML, 0);
    assert_non_null(str);

    assert_non_null(get_obs_ts(notif));
    
    /* 5. verify that event-time is later than or equal to observation timestamp */
    ots = obs_ts_to_ts(get_obs_ts(notif));
    assert_ts_later_or_equal(&ts, &ots);

    ret = asprintf(&exp,
            "<push-change-update xmlns=\"" NS_YP "\">\n"
            "  <id>%" PRIu32 "</id>\n"
            "  <datastore-changes>\n"
            "    <yang-patch>\n"
            "      <patch-id>patch-1</patch-id>\n"
            "      <edit>\n"
            "        <edit-id>edit-1</edit-id>\n"
            "        <operation>create</operation>\n"
            "        <target>/ietf-interfaces:interfaces/interface[name='eth0']</target>\n"
            "        <value>\n"
            "          <interface xmlns=\"" NS_IF "\">\n"
            "            <name>eth0</name>\n"
            "            <type xmlns:ianaift=\"" NS_IANAIF "\">ianaift:ethernetCsmacd</type>\n"
            "            <enabled>true</enabled>\n"
            "          </interface>\n"
            "        </value>\n"
            "      </edit>\n"
            "    </yang-patch>\n"
            "  </datastore-changes>\n"
            "  <timestamp xmlns=\"" NS_IYPO "\">%s</timestamp>\n"
            "  <point-in-time xmlns=\"" NS_IYPO "\">state-changed</point-in-time>\n"
            "</push-change-update>\n",
            sub_id, get_obs_ts(notif));
    assert_int_not_equal(ret, -1);
    assert_string_equal(str, exp);

    /* JSON format check for push-change-update with point-in-time=state-changed */
    {
        char *jstr = NULL, *jexp = NULL;
        lyd_print_mem(&jstr, notif, LYD_JSON, 0);
        assert_non_null(jstr);
        ret = asprintf(&jexp,
                "{\n"
                "  \"ietf-yang-push:push-change-update\": {\n"
                "    \"id\": %" PRIu32 ",\n"
                "    \"datastore-changes\": {\n"
                "      \"yang-patch\": {\n"
                "        \"patch-id\": \"patch-1\",\n"
                "        \"edit\": [\n"
                "          {\n"
                "            \"edit-id\": \"edit-1\",\n"
                "            \"operation\": \"create\",\n"
                "            \"target\": \"/ietf-interfaces:interfaces/interface[name='eth0']\",\n"
                "            \"value\": {\n"
                "              \"ietf-interfaces:interface\": {\n"
                "                \"name\": \"eth0\",\n"
                "                \"type\": \"ianaift:ethernetCsmacd\",\n"
                "                \"enabled\": \"true\"\n"
                "              }\n"
                "            }\n"
                "          }\n"
                "        ]\n"
                "      }\n"
                "    },\n"
                "    \"ietf-yp-observation:timestamp\": \"%s\",\n"
                "    \"ietf-yp-observation:point-in-time\": \"state-changed\"\n"
                "  }\n"
                "}\n",
                sub_id, get_obs_ts(notif));
        assert_int_not_equal(ret, -1);
        assert_string_equal(jstr, jexp);
        free(jstr);
        free(jexp);
    }

    free(str);
    free(exp);
    lyd_free_tree(notif);

    /* stop subscription and drain terminated notification */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id,
            "ietf-subscribed-notifications:no-such-subscription"));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);

    /* clean up */
    sr_delete_item(st->sess, "/ietf-interfaces:interfaces", 0);
    sr_apply_changes(st->sess, 0);
}

/**
 * TEST: Regression test for use-after-free SIGSEGV in srsn_sub_free.
 *
 * Bug: srsn_sub_free() for SRSN_YANG_PUSH_PERIODIC subscriptions destroyed
 * the update_sntimer mutex without first stopping the timer thread via
 * srsn_update_timer(NULL, NULL, &sub->update_sntimer). The timer thread
 * would then fire with a dangling `sub` pointer, corrupting the stack and
 * causing a SIGSEGV (observed as signal 11 in yangpushd on the device).
 *
 * Fix: add srsn_update_timer(NULL, NULL, &sub->update_sntimer) before the
 * mutex destroy in the SRSN_YANG_PUSH_PERIODIC branch of srsn_sub_free(),
 * mirroring the identical pattern used for the on-change dampening timer.
 *
 * This test creates a high-frequency periodic subscription, reads several
 * notifications to confirm the timer thread is actively looping, then
 * immediately terminates. Without the fix this reliably produces a SIGSEGV;
 * with the fix the subscription is destroyed cleanly.
 */
static void
test_periodic_free_while_timer_running(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif;
    int fd;
    uint32_t sub_id;
    struct timespec ts;
    int i;

    /* 50 ms period — timer fires very frequently, maximising the race window */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 50, NULL, NULL, &fd, &sub_id));

    /* Read several notifications to prove the timer thread is in full swing */
    for (i = 0; i < 5; ++i) {
        assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
        assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
        assert_non_null(notif);
        lyd_free_tree(notif);
    }

    /*
     * Terminate while the periodic timer thread may be mid-callback.
     * Without the fix this would SIGSEGV; with the fix srsn_sub_free
     * waits for the timer thread to exit before destroying the mutex.
     */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id,
            "ietf-subscribed-notifications:no-such-subscription"));

    /* Drain the subscription-terminated notification sent by srsn */
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);
}

/* TEST: envelope is off by default */
static void
test_envelope_default_off(void **state)
{
    (void)state;
    assert_int_equal(0, srsn_yp_ntf_envelope_enabled());
}

/* TEST: when envelope is enabled, push-update is wrapped in sx:structure envelope.
 *
 * Canonical wire format after lyd_print_mem on the parsed envelope node:
 *
 *   <envelope xmlns="urn:.../ietf-yp-notification">
 *     <event-time>TS</event-time>
 *     <sequence-number>1</sequence-number>
 *     <contents>
 *       <push-update xmlns="urn:.../ietf-yang-push">
 *         <id>SUB_ID</id>
 *         <datastore-contents>...</datastore-contents>
 *         <timestamp   xmlns="urn:.../ietf-yp-observation">TS</timestamp>
 *         <point-in-time xmlns="...">current-accounting</point-in-time>
 *       </push-update>
 *     </contents>
 *   </envelope>
 *
 * Two checks:
 *   1. The anydata inner tree (inner notification) is verified separately via
 *      lyd_find_path("contents") + lyd_print_mem on the inner tree.
 *   2. The full re-serialized envelope is checked against the expected string.
 */
static void
test_envelope_wrap(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif, *inner;
    int ret, fd;
    uint32_t sub_id;
    char *outer = NULL, *outer_exp = NULL;
    char *inner_str = NULL, *inner_exp = NULL;
    char *ts_str = NULL;
    struct lyd_node *contents_node = NULL, *hostname_node = NULL;
    const char *hostname = NULL;
    struct timespec ts, ots;

    /* set some configuration data */
    ret = sr_set_item_str(st->sess,
            "/ietf-interfaces:interfaces/interface[name='eth0']/type",
            "iana-if-type:ethernetCsmacd", NULL, 0);
    assert_int_equal(ret, SR_ERR_OK);
    assert_int_equal(SR_ERR_OK, sr_apply_changes(st->sess, 0));

    /* enable envelope */
    srsn_yp_ntf_set_envelope_enabled(1);
    assert_int_equal(1, srsn_yp_ntf_envelope_enabled());

    /* periodic subscription at 200 ms */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 200, NULL, NULL, &fd, &sub_id));

    /* wait for the first notification (arrives as envelope) */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    ts_str = ts_to_str(&ts);
    assert_non_null(ts_str);

    /* ---- 1. verify the inner push-update --------------------------------- */
    assert_int_equal(LY_SUCCESS,
            lyd_find_path(notif, "ietf-yp-notification:contents", 0, &contents_node));
    assert_non_null(contents_node);

    inner = ((struct lyd_node_any *)contents_node)->child;
    assert_non_null(inner);

    /* 5. verify that event-time is later than or equal to observation timestamp */
    ots = obs_ts_to_ts(get_obs_ts(inner));
    assert_ts_later_or_equal(&ts, &ots);

    lyd_print_mem(&inner_str, inner, LYD_XML, 0);
    assert_non_null(inner_str);

    ret = asprintf(&inner_exp,
            "<push-update xmlns=\"" NS_YP "\">\n"
            "  <id>%" PRIu32 "</id>\n"
            "  <datastore-contents>\n"
            "    <interfaces xmlns=\"" NS_IF "\">\n"
            "      <interface>\n"
            "        <name>eth0</name>\n"
            "        <type xmlns:ianaift=\"" NS_IANAIF "\">ianaift:ethernetCsmacd</type>\n"
            "      </interface>\n"
            "    </interfaces>\n"
            "  </datastore-contents>\n"
            "  <timestamp xmlns=\"" NS_IYPO "\">%s</timestamp>\n"
            "  <point-in-time xmlns=\"" NS_IYPO "\">current-accounting</point-in-time>\n"
            "</push-update>\n",
            sub_id, get_obs_ts(inner));
    assert_int_not_equal(ret, -1);
    assert_string_equal(inner_str, inner_exp);

    /* JSON format check for the inner push-update (anydata contents child) */
    {
        char *jstr = NULL, *jexp = NULL;
        lyd_print_mem(&jstr, inner, LYD_JSON, 0);
        assert_non_null(jstr);
        ret = asprintf(&jexp,
                "{\n"
                "  \"ietf-yang-push:push-update\": {\n"
                "    \"id\": %" PRIu32 ",\n"
                "    \"datastore-contents\": {\n"
                "      \"ietf-interfaces:interfaces\": {\n"
                "        \"interface\": [\n"
                "          {\n"
                "            \"name\": \"eth0\",\n"
                "            \"type\": \"iana-if-type:ethernetCsmacd\"\n"
                "          }\n"
                "        ]\n"
                "      }\n"
                "    },\n"
                "    \"ietf-yp-observation:timestamp\": \"%s\",\n"
                "    \"ietf-yp-observation:point-in-time\": \"current-accounting\"\n"
                "  }\n"
                "}\n",
                sub_id, get_obs_ts(inner));
        assert_int_not_equal(ret, -1);
        assert_string_equal(jstr, jexp);
        free(jstr);
        free(jexp);
    }

    free(inner_str);
    free(inner_exp);
    inner_str = inner_exp = NULL;

    /* ---- 2. verify the full re-serialized envelope ----------------------- */
    
    /* Extract hostname from the envelope to use in expected output */
    if (lyd_find_path(notif, "ietf-yp-notification:hostname", 0, &hostname_node) == LY_SUCCESS) {
        hostname = lyd_get_value(hostname_node);
    }
    assert_non_null(hostname);
    
    lyd_print_mem(&outer, notif, LYD_XML, 0);
    assert_non_null(outer);

    ret = asprintf(&outer_exp,
            "<envelope xmlns=\"" NS_IYPN "\">\n"
            "  <event-time>%s</event-time>\n"
            "  <hostname>%s</hostname>\n"
            "  <sequence-number>1</sequence-number>\n"
            "  <contents>\n"
            "    <push-update xmlns=\"" NS_YP "\">\n"
            "      <id>%" PRIu32 "</id>\n"
            "      <datastore-contents>\n"
            "        <interfaces xmlns=\"" NS_IF "\">\n"
            "          <interface>\n"
            "            <name>eth0</name>\n"
            "            <type xmlns:ianaift=\"" NS_IANAIF "\">ianaift:ethernetCsmacd</type>\n"
            "          </interface>\n"
            "        </interfaces>\n"
            "      </datastore-contents>\n"
            "      <timestamp xmlns=\"" NS_IYPO "\">%s</timestamp>\n"
            "      <point-in-time xmlns=\"" NS_IYPO "\">current-accounting</point-in-time>\n"
            "    </push-update>\n"
            "  </contents>\n"
            "</envelope>\n",
            ts_str, hostname, sub_id, get_obs_ts(inner));
    assert_int_not_equal(ret, -1);
    assert_string_equal(outer, outer_exp);

    /* JSON format check for the full envelope wrapping a push-update */
    {
        char *jstr = NULL, *jexp = NULL;
        lyd_print_mem(&jstr, notif, LYD_JSON, 0);
        assert_non_null(jstr);
        ret = asprintf(&jexp,
                "{\n"
                "  \"ietf-yp-notification:envelope\": {\n"
                "    \"event-time\": \"%s\",\n"
                "    \"hostname\": \"%s\",\n"
                "    \"sequence-number\": 1,\n"
                "    \"contents\": {\n"
                "      \"ietf-yang-push:push-update\": {\n"
                "        \"id\": %" PRIu32 ",\n"
                "        \"datastore-contents\": {\n"
                "          \"ietf-interfaces:interfaces\": {\n"
                "            \"interface\": [\n"
                "              {\n"
                "                \"name\": \"eth0\",\n"
                "                \"type\": \"iana-if-type:ethernetCsmacd\"\n"
                "              }\n"
                "            ]\n"
                "          }\n"
                "        },\n"
                "        \"ietf-yp-observation:timestamp\": \"%s\",\n"
                "        \"ietf-yp-observation:point-in-time\": \"current-accounting\"\n"
                "      }\n"
                "    }\n"
                "  }\n"
                "}\n",
                ts_str, hostname, sub_id, get_obs_ts(inner));
        assert_int_not_equal(ret, -1);
        assert_string_equal(jstr, jexp);
        free(jstr);
        free(jexp);
    }

    free(outer);
    free(outer_exp);
    free(ts_str);
    lyd_free_tree(notif);

    /* disable envelope before stopping so subscription-terminated is plain */
    srsn_yp_ntf_set_envelope_enabled(0);

    /* stop subscription and drain terminated notification */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id,
            "ietf-subscribed-notifications:no-such-subscription"));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);

    /* clean up */
    sr_delete_item(st->sess, "/ietf-interfaces:interfaces", 0);
    sr_apply_changes(st->sess, 0);
}

/* TEST: verify that observation timestamp is exactly the edit cycle start time.
 * Covers the corner case where the first push into a module still gets an accurate timestamp.
 */
static void
test_observation_timestamp_accuracy(void **state)
{
    struct state *st = *state;
    sr_session_ctx_t *sess_oper;
    struct lyd_node *notif;
    int fd;
    uint32_t sub_id;
    struct timespec ts;
    const char *obs_ts_str;
    char *exp_ts_str = NULL;
    struct sr_session_ctx_s *sess_internal;

    /* ensure envelope is disabled for this test */
    srsn_yp_ntf_set_envelope_enabled(0);

    /* 1. setup periodic subscription on operational DS at 30 sec interval so the timer does not
     *    fire before sr_apply_changes completes even under valgrind slowdown. */
    assert_int_equal(SR_ERR_OK, sr_session_start(st->conn, SR_DS_OPERATIONAL, &sess_oper));
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(sess_oper, SR_DS_OPERATIONAL, NULL, 30000, NULL, NULL, &fd, &sub_id));

    /* 2. perform first oper push into ietf-interfaces - this sets session->oper_edit_ts and then shm_mod->oper_push_ts */
    assert_int_equal(SR_ERR_OK, sr_set_item_str(sess_oper,
            "/ietf-interfaces:interfaces/interface[name='eth0']/type",
            "iana-if-type:ethernetCsmacd", NULL, 0));

    /* Capture the edit timestamp before apply so we have the lower bound. */
    sess_internal = (struct sr_session_ctx_s *)sess_oper;
    assert_int_not_equal(0, sess_internal->oper_edit_ts.tv_sec);
    exp_ts_str = ts_to_str(&sess_internal->oper_edit_ts);

    assert_int_equal(SR_ERR_OK, sr_apply_changes(sess_oper, 0));

    /* 3. terminate immediately — this triggers a final push-update carrying the committed
     *    oper_push_ts observation timestamp, then a subscription-terminated notification. */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id, "ietf-subscribed-notifications:no-such-subscription"));

    /* read push-update (observation timestamp) */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 5000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    /* 4. verify observation timestamp matches precisely */
    obs_ts_str = get_obs_ts(notif);
    assert_non_null(obs_ts_str);
    assert_string_equal(obs_ts_str, exp_ts_str);

    /* 5. verify that event-time is later than or equal to observation timestamp */
    assert_ts_later_or_equal(&ts, &sess_internal->oper_edit_ts);

    free(exp_ts_str);
    lyd_free_tree(notif);
    
    /* stop subscription and drain terminate notif */
    assert_int_equal(SR_ERR_OK, srsn_terminate(sub_id, "ietf-subscribed-notifications:no-such-subscription"));
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    lyd_free_tree(notif);
    close(fd);
    sr_session_stop(sess_oper);

    /* clean up operational data */
    sr_session_start(st->conn, SR_DS_OPERATIONAL, &sess_oper);
    sr_discard_oper_changes(sess_oper, NULL, 0);
    sr_apply_changes(sess_oper, 0);
    sr_session_stop(sess_oper);
}

int
main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_observation_periodic),
        cmocka_unit_test(test_observation_initial_state),
        cmocka_unit_test(test_observation_on_change),
        cmocka_unit_test(test_envelope_default_off),
        cmocka_unit_test(test_envelope_wrap),
        cmocka_unit_test(test_periodic_free_while_timer_running),
        cmocka_unit_test(test_observation_timestamp_accuracy),
    };

    /* modules installed/removed once for the whole test binary */
    return cmocka_run_group_tests(tests, setup, teardown);
}
