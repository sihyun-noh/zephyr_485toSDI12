#ifndef TEST_EEPROM_STORE_H_
#define TEST_EEPROM_STORE_H_

#include <stddef.h>
#include <sys/types.h>

int eeprom_store_read(off_t offset, void *buffer, size_t size);
int eeprom_store_write(off_t offset, const void *buffer, size_t size);

#endif
