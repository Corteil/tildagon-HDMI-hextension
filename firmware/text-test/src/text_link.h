// The I2C and SPI receivers. Both run on core0; video stays on core1.
#pragma once

void link_start(void);  // call after core1 has been launched
void link_poll(void);   // call often: the SPI ring holds about 1.6 ms at 10 MHz
