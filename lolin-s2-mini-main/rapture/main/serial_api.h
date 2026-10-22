#pragma once
void serial_api_start(void);
void serial_api_reboot_to_bootloader(void);   /* does not return */

/* Last log lines, oldest first; returns how many were copied (max 4). */
int serial_api_last_logs(char out[][100], int max);
/* 0 = no USB host, 1 = cable to a computer, 2 = a program has the port open */
int serial_api_usb_state(void);
