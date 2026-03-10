/**
 * @file sn_yp_notification.c
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief ietf-yp-notification envelope management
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

#include "sn_yp_notification.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libyang/libyang.h>

#include "common.h"
#include "compat.h"
#include "log.h"
#include "ly_wrap.h"
#include "sn_common.h"
#include "sysrepo.h"

/** @brief Global: is the notification envelope currently enabled? */
static ATOMIC_T g_yp_envelope_enabled;

/** @brief Change subscription for enable-notification-envelope configuration. */
static sr_subscription_ctx_t *yp_change_sub;

/** @brief Internal session used for config reading and the change subscription. */
static sr_session_ctx_t *yp_sess;

API int
srsn_yp_ntf_envelope_enabled(void)
{
    return (int)ATOMIC_LOAD_RELAXED(g_yp_envelope_enabled);
}

API void
srsn_yp_ntf_set_envelope_enabled(int enabled)
{
    ATOMIC_STORE_RELAXED(g_yp_envelope_enabled, (ATOMIC_T)enabled);
}

/**
 * @brief Change callback for ietf-yp-notification:enable-notification-envelope.
 */
static int
srsn_yp_ntf_change_cb(sr_session_ctx_t *session, uint32_t sub_id, const char *module_name,
        const char *xpath, sr_event_t event, uint32_t request_id, void *private_data)
{
    sr_data_t *data = NULL;
    const struct lyd_node *node;
    const char *val;
    int enabled = 0;

    (void)sub_id;
    (void)module_name;
    (void)xpath;
    (void)request_id;
    (void)private_data;

    SR_LOG_DBG("srsn_yp_ntf_change_cb: event=%d", event);
    if (event != SR_EV_CHANGE) {
        return SR_ERR_OK;
    }

    if (sr_get_data(session,
            "/ietf-subscribed-notifications:subscriptions/ietf-yp-notification:enable-notification-envelope",
            1, 0, 0, &data)) {
        /* Module absent or data not found — keep current state */
        SR_LOG_WRN("srsn_yp_ntf_change_cb: failed to read enable-notification-envelope config");
        return SR_ERR_OK;
    }

    if (data && data->tree) {
        node = data->tree;
        val = lyd_get_value(node);
        SR_LOG_INF("srsn_yp_ntf_change_cb: enable-notification-envelope = %s", val ? val : "NULL");
        if (val && !strcmp(val, "true")) {
            enabled = 1;
        }
    }
    sr_release_data(data);

    ATOMIC_STORE_RELAXED(g_yp_envelope_enabled, (ATOMIC_T)enabled);
    SR_LOG_INF("ietf-yp-notification: envelope %s", enabled ? "ENABLED" : "DISABLED");

    return SR_ERR_OK;
}

API sr_error_info_t *
srsn_yp_ntf_init(sr_conn_ctx_t *conn)
{
    sr_error_info_t *err_info = NULL;
    const struct ly_ctx *ly_ctx;
    sr_data_t *data = NULL;
    const struct lyd_node *node;
    const char *val;
    ATOMIC_T enabled = 0;

    SR_LOG_INF("srsn_yp_ntf_init: starting envelope initialization");
    ATOMIC_STORE_RELAXED(g_yp_envelope_enabled, 0);

    /* Skip initialisation if the module is not installed. */
    ly_ctx = sr_acquire_context(conn);
    if (!ly_ctx_get_module_implemented(ly_ctx, "ietf-yp-notification")) {
        SR_LOG_INF("srsn_yp_ntf_init: ietf-yp-notification module not installed, skipping");
        sr_release_context(conn);
        return NULL;
    }
    SR_LOG_INF("srsn_yp_ntf_init: ietf-yp-notification module found");
    sr_release_context(conn);

    /* Create a dedicated internal session for config access and change sub. */
    if (sr_session_start(conn, SR_DS_RUNNING, &yp_sess)) {
        sr_errinfo_new(&err_info, SR_ERR_INTERNAL, "Failed to start ietf-yp-notification session.");
        SR_LOG_WRN("srsn_yp_ntf_init: Failed to start session: %s", err_info->err[0].message);
        return err_info;
    }

    /* Read the initial value of enable-notification-envelope. */
    if (!sr_get_data(yp_sess,
            "/ietf-subscribed-notifications:subscriptions/ietf-yp-notification:enable-notification-envelope",
            1, 0, 0, &data)) {
        if (data && data->tree) {
            node = data->tree;
            val = lyd_get_value(node);
            SR_LOG_INF("srsn_yp_ntf_init: read enable-notification-envelope = %s", val ? val : "NULL");
            if (val && !strcmp(val, "true")) {
                enabled = 1;
            }
        } else {
            SR_LOG_INF("srsn_yp_ntf_init: no data found for enable-notification-envelope (data=%p, tree=%p)",
                    (void *)data, (void *)(data ? data->tree : NULL));
        }
        sr_release_data(data);
    } else {
        SR_LOG_WRN("srsn_yp_ntf_init: failed to read enable-notification-envelope config");
    }
    SR_LOG_INF("srsn_yp_ntf_init: setting envelope enabled=%u", (unsigned)enabled);
    ATOMIC_STORE_RELAXED(g_yp_envelope_enabled, enabled);

    /* Subscribe to future changes. Non-fatal if it fails. */
    if (sr_module_change_subscribe(yp_sess, "ietf-yp-notification",
            "/ietf-subscribed-notifications:subscriptions/ietf-yp-notification:enable-notification-envelope",
            srsn_yp_ntf_change_cb, NULL, 0, SR_SUBSCR_DEFAULT, &yp_change_sub)) {
        SR_LOG_WRN("Failed to subscribe to ietf-yp-notification changes; "
                "envelope will not react to config changes.");
    }

    SR_LOG_INF("srsn_yp_ntf_init: complete, envelope is %s",
            ATOMIC_LOAD_RELAXED(g_yp_envelope_enabled) ? "ENABLED" : "DISABLED");
    return NULL;
}

API void
srsn_yp_ntf_destroy(void)
{
    if (yp_change_sub) {
        sr_unsubscribe(yp_change_sub);
        yp_change_sub = NULL;
    }
    if (yp_sess) {
        sr_session_stop(yp_sess);
        yp_sess = NULL;
    }
    ATOMIC_STORE_RELAXED(g_yp_envelope_enabled, 0);
}

API sr_error_info_t *
srsn_yp_ntf_build_envelope(struct srsn_sub *sub, const struct timespec *ts,
        const struct lyd_node *ly_ntf, struct lyd_node **ly_env)
{
    sr_error_info_t *err_info = NULL;
    const struct ly_ctx *ly_ctx = LYD_CTX(ly_ntf);
    struct lyd_node *env = NULL;
    char *ts_str = NULL, *ntf_xml = NULL;
    char seq_buf[32], hostname[256];
    uint32_t ntf_xml_len = 0;

    *ly_env = NULL;

    SR_LOG_DBG("srsn_yp_ntf_build_envelope: starting for sub_id=%"PRIu32, sub->id);

    /* Build the envelope root node via sx:structure path. */
    if (lyd_new_path(NULL, ly_ctx, "/ietf-yp-notification:envelope", NULL, 0, &env) != LY_SUCCESS) {
        sr_errinfo_new(&err_info, SR_ERR_LY, "%s", ly_last_logmsg());
        SR_LOG_WRN("srsn_yp_ntf_build_envelope: failed to create envelope root: %s", ly_last_logmsg());
        goto cleanup;
    }
    SR_LOG_DBG("srsn_yp_ntf_build_envelope: envelope root created");

    /* event-time */
    if ((err_info = sr_ly_time_ts2str(ts, &ts_str))) {
        SR_LOG_WRN("srsn_yp_ntf_build_envelope: failed to convert timestamp");
        goto cleanup;
    }
    if (lyd_new_path(env, ly_ctx, "ietf-yp-notification:event-time", ts_str, 0, NULL) != LY_SUCCESS) {
        sr_errinfo_new(&err_info, SR_ERR_LY, "%s", ly_last_logmsg());
        SR_LOG_WRN("srsn_yp_ntf_build_envelope: failed to add event-time: %s", ly_last_logmsg());
        goto cleanup;
    }

    /* hostname — system hostname */
    if (gethostname(hostname, sizeof hostname) == 0) {
        hostname[sizeof hostname - 1] = '\0';  /* ensure null-termination */
        /* Ignore the return: the feature guard may cause LY_ENOT. */
        lyd_new_path(env, ly_ctx, "ietf-yp-notification:hostname", hostname, 0, NULL);
    }

    /* sequence-number — per-process global counter (1 to 2^32) */
    static ATOMIC_T seq_counter = ATOMIC_VAR_INIT(0);
    uint32_t seq_num = ATOMIC_INC_RELAXED(seq_counter) + 1;  /* Start from 1 */
    snprintf(seq_buf, sizeof seq_buf, "%" PRIu32, seq_num);
    /* Ignore the return: the feature guard may cause LY_ENOT. */
    lyd_new_path(env, ly_ctx, "ietf-yp-notification:sequence-number", seq_buf, 0, NULL);

    /* contents — serialize the notification as XML and set as anydata */
    if ((err_info = sr_lyd_print_data(ly_ntf, LYD_XML, 0, -1, &ntf_xml, &ntf_xml_len))) {
        SR_LOG_WRN("srsn_yp_ntf_build_envelope: failed to serialize notification to XML");
        goto cleanup;
    }
    if (lyd_new_path(env, ly_ctx, "ietf-yp-notification:contents", ntf_xml, 0, NULL) != LY_SUCCESS) {
        sr_errinfo_new(&err_info, SR_ERR_LY, "%s", ly_last_logmsg());
        SR_LOG_WRN("srsn_yp_ntf_build_envelope: failed to add contents: %s", ly_last_logmsg());
        goto cleanup;
    }

    *ly_env = env;
    env = NULL;

cleanup:
    free(ts_str);
    free(ntf_xml);
    lyd_free_all(env);
    return err_info;
}
