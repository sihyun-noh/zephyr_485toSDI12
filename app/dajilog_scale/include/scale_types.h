/* SPDX-License-Identifier: Apache-2.0 */

#ifndef DAJILOG_SCALE_TYPES_H_
#define DAJILOG_SCALE_TYPES_H_

#include <stdbool.h>
#include <stdint.h>
#include <limits.h>

enum scale_calibration_state {
	SCALE_CAL_IDLE = 0,
	SCALE_CAL_ZERO_WAIT_STABLE,
	SCALE_CAL_ZERO_CAPTURED,
	SCALE_CAL_SPAN_WAIT_STABLE,
	SCALE_CAL_REVIEW_READY,
	SCALE_CAL_SAVE_PENDING,
	SCALE_CAL_FAILED,
};

enum scale_command {
	SCALE_CMD_GET_STATUS = 0,
	SCALE_CMD_CAL_START,
	SCALE_CMD_CAL_SET_REFERENCE_MG,
	SCALE_CMD_CAL_SET_DIVISION_G,
	SCALE_CMD_CAL_ZERO_CAPTURE,
	SCALE_CMD_CAL_SPAN_CAPTURE,
	SCALE_CMD_CAL_SAVE,
	SCALE_CMD_CAL_CANCEL,
	SCALE_CMD_TARE_SET,
	SCALE_CMD_TARE_CLEAR,
};

struct scale_calibration {
	bool valid;
	uint16_t division_g;
	int32_t zero_raw;
	int32_t span_raw;
	int32_t reference_weight_mg;
	uint32_t sequence;
};

struct scale_state {
	bool ready;
	bool value_valid;
	bool stable;
	bool tare_active;
	int last_error;
	int last_command_error;
	int32_t latest_raw;
	int32_t filtered_raw;
	int32_t p2p_raw;
	int32_t gross_weight_mg;
	int32_t tare_weight_mg;
	int32_t net_weight_mg;
	uint32_t sample_count;
	enum scale_calibration_state calibration_state;
	struct scale_calibration calibration;
	struct scale_calibration pending_calibration;
	bool pending_division_set;
};

struct scale_command_msg {
	enum scale_command command;
	uint8_t sequence;
	int32_t value_mg;
};

struct scale_command_result {
	uint8_t sequence;
	enum scale_command command;
	enum scale_calibration_state state;
	int error;
};

static inline bool scale_division_valid(uint16_t division_g)
{
	return division_g == 1U || division_g == 2U || division_g == 5U ||
	       division_g == 10U || division_g == 20U || division_g == 50U ||
	       division_g == 100U;
}

static inline int32_t scale_round_to_division_mg(int64_t net_mg,
						uint16_t division_g)
{
	if (scale_division_valid(division_g)) {
		int64_t step = (int64_t)division_g * 1000;

		net_mg = net_mg >= 0 ? ((net_mg + step / 2) / step) * step :
					     ((net_mg - step / 2) / step) * step;
	}
	if (net_mg > INT32_MAX) {
		return INT32_MAX;
	}
	if (net_mg < INT32_MIN) {
		return INT32_MIN;
	}
	return (int32_t)net_mg;
}

#endif /* DAJILOG_SCALE_TYPES_H_ */
