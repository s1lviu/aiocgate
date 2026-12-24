#pragma once
#include "igate.h"
#include "usb/uac2_host.h"

void rx_fault(void);
void stream_event(uac2_host_device_handle_t h,uac2_host_device_event_t e,void *arg);
extern atomic_bool lost;
bool radio_transmit(uac2_host_device_handle_t rx,uint8_t addr,job_t *job);
extern atomic_bool radio_in_use;
