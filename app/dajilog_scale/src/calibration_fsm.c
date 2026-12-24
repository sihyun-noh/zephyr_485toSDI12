/* SPDX-License-Identifier: Apache-2.0 */

#include "calibration_fsm.h"

#include <errno.h>
#include <stddef.h>

void calibration_fsm_reset(struct scale_state *state)
{
	state->pending_calibration = (struct scale_calibration){0};
	state->pending_division_set = false;
	state->calibration_state = SCALE_CAL_IDLE;
}

int calibration_fsm_handle(struct scale_state *state,
			   const struct scale_command_msg *command)
{
	if (state == NULL || command == NULL) {
		return -EINVAL;
	}

	switch (command->command) {
	case SCALE_CMD_CAL_START:
		if (state->calibration_state != SCALE_CAL_IDLE) {
			return -EBUSY;
		}
		state->pending_calibration = (struct scale_calibration){
			.division_g = scale_division_valid(state->calibration.division_g) ?
				state->calibration.division_g : 10U,
			.sequence = state->calibration.sequence,
		};
		state->pending_division_set = false;
		state->calibration_state = SCALE_CAL_ZERO_WAIT_STABLE;
		return 0;
	case SCALE_CMD_CAL_ZERO_CAPTURE:
		if (state->calibration_state != SCALE_CAL_ZERO_WAIT_STABLE) {
			return -EPERM;
		}
		if (!state->stable) {
			return -EAGAIN;
		}
		state->pending_calibration.zero_raw = state->filtered_raw;
		state->calibration_state = SCALE_CAL_ZERO_CAPTURED;
		return 0;
	case SCALE_CMD_CAL_SET_REFERENCE_MG:
		if (state->calibration_state != SCALE_CAL_ZERO_CAPTURED) {
			return -EPERM;
		}
		if (command->value_mg <= 0) {
			return -EINVAL;
		}
		state->pending_calibration.reference_weight_mg = command->value_mg;
		state->calibration_state = SCALE_CAL_SPAN_WAIT_STABLE;
		return 0;
	case SCALE_CMD_CAL_SET_DIVISION_G:
		if (state->calibration_state != SCALE_CAL_REVIEW_READY) {
			return -EPERM;
		}
		if (command->value_mg <= 0 || command->value_mg > UINT16_MAX ||
		    !scale_division_valid((uint16_t)command->value_mg)) {
			return -EINVAL;
		}
		state->pending_calibration.division_g = (uint16_t)command->value_mg;
		state->pending_division_set = true;
		return 0;
	case SCALE_CMD_CAL_SPAN_CAPTURE:
		if (state->calibration_state != SCALE_CAL_SPAN_WAIT_STABLE) {
			return -EPERM;
		}
		if (!state->stable) {
			return -EAGAIN;
		}
		state->pending_calibration.span_raw = state->filtered_raw;
		if (state->pending_calibration.span_raw ==
		    state->pending_calibration.zero_raw) {
			state->calibration_state = SCALE_CAL_FAILED;
			return -ERANGE;
		}
		state->pending_calibration.valid = true;
		state->calibration_state = SCALE_CAL_REVIEW_READY;
		return 0;
	case SCALE_CMD_CAL_SAVE:
		if (state->calibration_state != SCALE_CAL_REVIEW_READY ||
		    !state->pending_calibration.valid || !state->pending_division_set) {
			return -EPERM;
		}
		state->calibration_state = SCALE_CAL_SAVE_PENDING;
		return 0;
	case SCALE_CMD_CAL_CANCEL:
		calibration_fsm_reset(state);
		return 0;
	default:
		return -ENOTSUP;
	}
}

const char *calibration_state_name(enum scale_calibration_state state)
{
	switch (state) {
	case SCALE_CAL_IDLE:
		return "IDLE";
	case SCALE_CAL_ZERO_WAIT_STABLE:
		return "ZERO_WAIT_STABLE";
	case SCALE_CAL_ZERO_CAPTURED:
		return "ZERO_CAPTURED";
	case SCALE_CAL_SPAN_WAIT_STABLE:
		return "SPAN_WAIT_STABLE";
	case SCALE_CAL_REVIEW_READY:
		return "REVIEW_READY";
	case SCALE_CAL_SAVE_PENDING:
		return "SAVE_PENDING";
	case SCALE_CAL_FAILED:
		return "FAILED";
	default:
		return "UNKNOWN";
	}
}
