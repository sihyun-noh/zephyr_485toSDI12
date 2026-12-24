#ifndef TEST_ZEPHYR_CAN_H_
#define TEST_ZEPHYR_CAN_H_

#include <stdint.h>

#define CAN_FRAME_IDE 1U

struct can_frame {
	uint32_t id;
	uint8_t dlc;
	uint8_t flags;
	uint8_t data[8];
};

#endif
