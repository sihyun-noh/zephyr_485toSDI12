#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/sys/crc.h>

#include "calibration_fsm.h"
#include "calibration_store.h"
#include "scale_can_protocol.h"

static uint8_t eeprom[512];
static bool fail_write;

int eeprom_store_read(off_t offset, void *buffer, size_t size)
{
	if (offset < 0 || (size_t)offset + size > sizeof(eeprom)) return -EINVAL;
	memcpy(buffer, &eeprom[offset], size);
	return 0;
}

int eeprom_store_write(off_t offset, const void *buffer, size_t size)
{
	if (fail_write) return -EIO;
	if (offset < 0 || (size_t)offset + size > sizeof(eeprom)) return -EINVAL;
	memcpy(&eeprom[offset], buffer, size);
	return 0;
}

static struct scale_command_msg command(enum scale_command type, int32_t value)
{
	return (struct scale_command_msg){ .command = type, .value_mg = value };
}

static void test_pending_calibration(void)
{
	struct scale_state state = {
		.calibration = { .valid = true, .division_g = 10, .zero_raw = 100,
			.span_raw = 1000, .reference_weight_mg = 10000000, .sequence = 7 },
	};
	struct scale_command_msg cmd = command(SCALE_CMD_CAL_START, 0);
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	assert(state.calibration.valid && state.calibration.sequence == 7);
	assert(!state.pending_calibration.valid && !state.pending_division_set);

	cmd = command(SCALE_CMD_CAL_ZERO_CAPTURE, 0);
	assert(calibration_fsm_handle(&state, &cmd) == -EAGAIN);
	state.stable = true;
	state.filtered_raw = 200;
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	cmd = command(SCALE_CMD_CAL_SET_REFERENCE_MG, 14000000);
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	state.filtered_raw = 1500;
	cmd = command(SCALE_CMD_CAL_SPAN_CAPTURE, 0);
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	cmd = command(SCALE_CMD_CAL_SAVE, 0);
	assert(calibration_fsm_handle(&state, &cmd) == -EPERM);
	cmd = command(SCALE_CMD_CAL_SET_DIVISION_G, 3);
	assert(calibration_fsm_handle(&state, &cmd) == -EINVAL);
	cmd.value_mg = 5;
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	cmd = command(SCALE_CMD_CAL_SAVE, 0);
	assert(calibration_fsm_handle(&state, &cmd) == 0);
	assert(state.calibration.valid && state.calibration.division_g == 10);
	assert(state.pending_calibration.valid && state.pending_calibration.division_g == 5);
	calibration_fsm_reset(&state);
	assert(state.calibration.valid && state.calibration.division_g == 10);
	assert(!state.pending_calibration.valid);
}

struct legacy_record {
	uint32_t magic;
	uint16_t version;
	uint16_t reserved;
	uint32_t sequence;
	int32_t zero_raw;
	int32_t span_raw;
	int32_t reference_weight_mg;
	uint32_t crc32;
};

static void test_store_migration_and_failure(void)
{
	struct legacy_record legacy = {
		.magic = 0x444a4341U, .version = 1, .sequence = 4,
		.zero_raw = 100, .span_raw = 1000, .reference_weight_mg = 10000000,
	};
	struct scale_calibration loaded = {0};
	legacy.crc32 = crc32_ieee((const uint8_t *)&legacy,
				  offsetof(struct legacy_record, crc32));
	memset(eeprom, 0xff, sizeof(eeprom));
	memcpy(&eeprom[0x100], &legacy, sizeof(legacy));
	assert(calibration_store_load(&loaded) == 0);
	assert(loaded.valid && loaded.division_g == 10 && loaded.sequence == 4);
	loaded.division_g = 5;
	fail_write = true;
	assert(calibration_store_save(&loaded) == -EIO);
	assert(loaded.sequence == 4);
	fail_write = false;
	assert(calibration_store_save(&loaded) == 0);
	assert(loaded.sequence == 5);
	assert(calibration_store_load(&loaded) == 0 && loaded.division_g == 5);
	eeprom[0] ^= 1U;
	assert(calibration_store_load(&loaded) == 0);
	assert(loaded.sequence == 4 && loaded.division_g == 10);
}

static void test_can_frames(void)
{
	struct can_frame frame = {
		.id = SCALE_CAN_ID_COMMAND, .dlc = 8,
		.data = { 1, SCALE_CAN_OP_CAL_SET_DIVISION_G, 42, 0, 5, 0, 0, 0 },
	};
	struct scale_command_msg decoded;
	struct scale_command_result result = {
		.sequence = 42, .state = SCALE_CAL_REVIEW_READY, .error = -EAGAIN,
	};
	struct scale_state state = {
		.calibration = { .valid = true, .division_g = 10 },
		.pending_calibration = { .division_g = 5 },
		.calibration_state = SCALE_CAL_REVIEW_READY,
	};
	assert(scale_can_decode_command(&frame, &decoded) == 0);
	assert(decoded.command == SCALE_CMD_CAL_SET_DIVISION_G && decoded.value_mg == 5);
	scale_can_encode_ack(&frame, &result);
	assert(frame.id == SCALE_CAN_ID_RESPONSE && frame.data[1] == SCALE_CAN_OP_ACK);
	assert(frame.data[2] == 42 && frame.data[3] == SCALE_CAL_REVIEW_READY);
	assert(frame.data[4] == (uint8_t)-EAGAIN);
	scale_can_encode_config(&frame, &state, 43);
	assert(frame.data[1] == SCALE_CAN_OP_CONFIG && frame.data[2] == 43);
	assert(frame.data[3] == 3 && frame.data[4] == 10 && frame.data[6] == 5);
}

static void test_division_rounding(void)
{
	assert(scale_round_to_division_mg(4999, 10) == 0);
	assert(scale_round_to_division_mg(5000, 10) == 10000);
	assert(scale_round_to_division_mg(-4999, 10) == 0);
	assert(scale_round_to_division_mg(-5000, 10) == -10000);
	assert(scale_round_to_division_mg(7499, 5) == 5000);
	assert(scale_round_to_division_mg(7500, 5) == 10000);
}

int main(void)
{
	test_pending_calibration();
	test_store_migration_and_failure();
	test_can_frames();
	test_division_rounding();
	puts("scale calibration host tests passed");
	return 0;
}
