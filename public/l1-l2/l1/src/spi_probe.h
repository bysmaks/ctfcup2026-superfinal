#ifndef SPI_PROBE_H
#define SPI_PROBE_H
#include <stdbool.h>
/* Тест SPI; не настраивает рабочий радиоканал и ничего не передаёт в эфир. */
bool spi_probe_run(void);
#endif
