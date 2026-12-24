/* SPDX-License-Identifier: Apache-2.0 */

#include "scale_can_service.h"

#include <errno.h>

#include "scale_can_protocol.h"

K_THREAD_STACK_DEFINE(scale_can_service_stack, CONFIG_SCALE_CAN_THREAD_STACK_SIZE);

#define SCALE_COMMAND_RETRY_WINDOW_MS 2000

static bool same_command(const struct scale_command_msg *a,
			 const struct scale_command_msg *b)
{
	return a->sequence == b->sequence && a->command == b->command &&
	       a->value_mg == b->value_mg;
}

static bool scale_can_is_device_info_request(const struct scale_can_service *ctx,
					      const struct can_frame *frame)
{
	struct dajilog_device_profile_state profile;

	if (ctx->device_info == NULL || ctx->device_info->profile == NULL) {
		return false;
	}

	dajilog_device_profile_get(ctx->device_info->profile, &profile);
	return profile.valid &&
	       frame->id == DAJILOG_DEVICE_INFO_REQUEST_BASE_ID + profile.data.node_id;
}

static struct dajilog_device_runtime scale_can_runtime_state(
	const struct scale_state *state)
{
	if (!state->ready || !state->value_valid || !state->calibration.valid ||
	    state->last_error != 0) {
		return (struct dajilog_device_runtime){
			.health = DAJILOG_DEVICE_HEALTH_DEGRADED,
			.last_error = state->last_error,
		};
	}

	return (struct dajilog_device_runtime){
		.health = DAJILOG_DEVICE_HEALTH_READY,
		.last_error = 0,
	};
}

static void scale_can_handle_device_info(struct scale_can_service *ctx,
					 const struct can_frame *request)
{
	struct can_frame response;
	struct scale_state state;
	struct dajilog_device_runtime runtime;
	int ret;

	scale_service_state_get(ctx->scale, &state);
	runtime = scale_can_runtime_state(&state);
	ret = dajilog_device_info_handle_request(ctx->device_info, &runtime,
					 request, &response);
	if (ret == 0) {
		ret = can_bus_send(ctx->bus, &response);
	}

	if (IS_ENABLED(CONFIG_SCALE_CAN_DIAGNOSTIC)) {
		printk("DEVICE INFO req=0x%03x op=0x%02x seq=%u response=0x%03x ret=%d health=%u\r\n",
		       request->id, request->data[1], request->data[2],
		       ret == 0 ? response.id : 0U,
		       ret, runtime.health);
	}
}

static void scale_can_send_result(struct scale_can_service *ctx,
				  const struct scale_command_result *result)
{
	struct can_frame ack;
	int ret;

	scale_can_encode_ack(&ack, result);
	ret = can_bus_send(ctx->bus, &ack);
	if (IS_ENABLED(CONFIG_SCALE_CAN_DIAGNOSTIC)) {
		printk("SCALE CAN ACK seq=%u cmd=%d state=%d error=%d tx=%d\r\n",
		       result->sequence, result->command, result->state,
		       result->error, ret);
	}
}

static void scale_can_service_thread(void *arg1, void *arg2, void *arg3)
{
	struct scale_can_service *ctx = arg1;
	int64_t next_measurement = k_uptime_get();
	struct scale_command_msg inflight_command = {0};
	struct scale_command_msg completed_command = {0};
	struct scale_command_result completed_result = {0};
	int64_t completed_at = 0;
	bool inflight = false;
	bool completed = false;

	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (1) {
		struct can_frame rx;
		struct scale_command_msg command;
		struct scale_state state;
		struct scale_command_result result;
		bool duplicate = false;
		int ret;

		while (scale_service_result_get(ctx->scale, &result) == 0) {
			scale_can_send_result(ctx, &result);
			if (inflight && result.sequence == inflight_command.sequence &&
			    result.command == inflight_command.command) {
				completed_command = inflight_command;
				completed_result = result;
				completed_at = k_uptime_get();
				completed = true;
				inflight = false;
			}
		}

		ret = can_bus_receive(ctx->bus, &rx, K_MSEC(50));
		if (ret == 0 && scale_can_is_device_info_request(ctx, &rx)) {
			scale_can_handle_device_info(ctx, &rx);
		} else if (ret == 0 && rx.id == SCALE_CAN_ID_COMMAND &&
			   (rx.flags & CAN_FRAME_IDE) == 0U && rx.dlc == 8 &&
			   rx.data[0] == SCALE_CAN_PROTOCOL_VERSION &&
			   rx.data[1] == SCALE_CAN_OP_GET_CONFIG) {
			struct can_frame config;

			scale_service_state_get(ctx->scale, &state);
			scale_can_encode_config(&config, &state, rx.data[2]);
			(void)can_bus_send(ctx->bus, &config);
		} else if (ret == 0 && rx.id == SCALE_CAN_ID_COMMAND) {
			ret = scale_can_decode_command(&rx, &command);
			if (ret == 0) {
				if (command.command == SCALE_CMD_GET_STATUS) {
					ret = 0;
				} else if (inflight && same_command(&command, &inflight_command)) {
					duplicate = true;
				} else if (completed &&
					   k_uptime_get() - completed_at < SCALE_COMMAND_RETRY_WINDOW_MS &&
					   same_command(&command, &completed_command)) {
					scale_can_send_result(ctx, &completed_result);
					duplicate = true;
				} else if (inflight) {
					ret = -EBUSY;
				} else {
					ret = scale_service_post_command(ctx->scale, &command);
					if (ret == 0) {
						inflight_command = command;
						inflight = true;
					}
				}
				if (!duplicate && IS_ENABLED(CONFIG_SCALE_CAN_DIAGNOSTIC)) {
					printk("SCALE CAN RX std id=0x%03x op=0x%02x seq=%u value_mg=%ld post=%d\r\n",
					       rx.id, rx.data[1], command.sequence,
					       (long)command.value_mg, ret);
				}

				if (!duplicate && command.command == SCALE_CMD_GET_STATUS) {
					struct can_frame status;

					scale_service_state_get(ctx->scale, &state);
					scale_can_encode_status(&status, &state, command.sequence);
					(void)can_bus_send(ctx->bus, &status);
				} else if (!duplicate && ret != 0) {
					scale_service_state_get(ctx->scale, &state);
					result = (struct scale_command_result){
						.sequence = command.sequence,
						.command = command.command,
						.state = state.calibration_state,
						.error = ret,
					};
					scale_can_send_result(ctx, &result);
				}
			} else if (IS_ENABLED(CONFIG_SCALE_CAN_DIAGNOSTIC)) {
				printk("SCALE CAN RX reject id=0x%03x op=0x%02x ret=%d\r\n",
				       rx.id, rx.data[1], ret);
			}
		}

		if (k_uptime_get() < next_measurement) {
			continue;
		}

		scale_service_state_get(ctx->scale, &state);
		if (state.value_valid) {
			struct can_frame tx;

			scale_can_encode_measurement(&tx, &state);
			ret = can_bus_send(ctx->bus, &tx);
			if (IS_ENABLED(CONFIG_SCALE_CAN_DIAGNOSTIC)) {
				printk("SCALE CAN TX std id=0x%03x net_mg=%ld stable=%d ret=%d\r\n",
				       tx.id, (long)state.net_weight_mg, state.stable, ret);
			}
		}
		next_measurement += CONFIG_SCALE_CAN_MEASUREMENT_PERIOD_MS;
	}
}

int scale_can_service_init(struct scale_can_service *ctx, struct can_bus *bus,
			   struct scale_service *scale,
			   struct dajilog_device_info *device_info)
{
	if (ctx == NULL || bus == NULL || scale == NULL || device_info == NULL) {
		return -EINVAL;
	}

	ctx->bus = bus;
	ctx->scale = scale;
	ctx->device_info = device_info;
	return 0;
}

int scale_can_service_start(struct scale_can_service *ctx)
{
	if (ctx == NULL || ctx->bus == NULL || ctx->scale == NULL ||
	    ctx->device_info == NULL) {
		return -EINVAL;
	}

	k_thread_create(&ctx->thread, scale_can_service_stack,
			K_THREAD_STACK_SIZEOF(scale_can_service_stack), scale_can_service_thread,
			ctx, NULL, NULL, CONFIG_SCALE_CAN_THREAD_PRIORITY, 0, K_NO_WAIT);
	return 0;
}
