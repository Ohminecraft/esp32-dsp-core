#pragma once
#include "../nvs.h"
enum { SPI2_HOST = 1, SPI_DMA_CH_AUTO = 3 };
struct spi_bus_config_t { int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz; };
esp_err_t spi_bus_initialize(int host, const spi_bus_config_t* c, int dma);
