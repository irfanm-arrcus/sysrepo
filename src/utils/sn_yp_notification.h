/**
 * @file sn_yp_notification.h
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief ietf-yp-notification envelope management header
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

#ifndef SN_YP_NOTIFICATION_H_
#define SN_YP_NOTIFICATION_H_

#define _GNU_SOURCE

#include <time.h>

#include "sysrepo.h"

struct srsn_sub;

/**
 * @brief Pipe message type: LYB-serialised yang notification (original format).
 */
#define SRSN_PIPE_TYPE_NOTIF    0U

/**
 * @brief Pipe message type: XML-serialised ietf-yp-notification:envelope.
 */
#define SRSN_PIPE_TYPE_ENVELOPE 1U

/**
 * @brief Return non-zero if the notification envelope is currently enabled.
 */
int srsn_yp_ntf_envelope_enabled(void);

/**
 * @brief Directly set the envelope-enabled state (primarily for tests).
 *
 * @param[in] enabled Non-zero to enable, zero to disable.
 */
void srsn_yp_ntf_set_envelope_enabled(int enabled);

/**
 * @brief Initialise envelope management: read initial config, subscribe to
 *        changes of enable-notification-envelope. No-op if ietf-yp-notification
 *        module is not installed.
 *
 * @param[in] conn Sysrepo connection.
 * @return err_info on error, NULL on success.
 */
sr_error_info_t *srsn_yp_ntf_init(sr_conn_ctx_t *conn);

/**
 * @brief Destroy envelope management (unsubscribe change callback, stop session).
 */
void srsn_yp_ntf_destroy(void);

/**
 * @brief Build a sx:structure envelope wrapping @p ly_ntf.
 *
 * Increments sub->seq_number, sets event-time from @p ts, embeds
 * @p ly_ntf serialised as XML in the anydata contents leaf.
 *
 * @param[in]  sub     Subscription (seq_number is incremented here).
 * @param[in]  ts      Event timestamp for the event-time leaf.
 * @param[in]  ly_ntf  The yang-push notification node to wrap.
 * @param[out] ly_env  Newly created envelope; caller must free with lyd_free_all().
 * @return err_info on error, NULL on success.
 */
sr_error_info_t *srsn_yp_ntf_build_envelope(struct srsn_sub *sub, const struct timespec *ts,
        const struct lyd_node *ly_ntf, struct lyd_node **ly_env);

#endif /* SN_YP_NOTIFICATION_H_ */
