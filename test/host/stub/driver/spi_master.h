#pragma once
#include "../nvs.h"
enum { SPI2_HOST = 1, SPI_DMA_CH_AUTO = 3 };
struct spi_bus_config_t { int mosi_io_num, miso_io_num, sclk_io_num, quadwp_io_num, quadhd_io_num, max_transfer_sz; };
esp_err_t spi_bus_initialize(int host, const spi_bus_config_t* c, int dma);
struct spi_device_interface_config_t { int mode, clock_speed_hz, spics_io_num, queue_size; };
typedef struct spi_device_t* spi_device_handle_t;
struct spi_transaction_t { size_t length; const void* tx_buffer; void* rx_buffer; };
esp_err_t spi_bus_add_device(int host, const spi_device_interface_config_t* c, spi_device_handle_t* to);
esp_err_t spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t* t);
