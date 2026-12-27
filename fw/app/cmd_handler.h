#ifndef CMD_HANDLER_H
#define CMD_HANDLER_H

#include <stdint.h>

void cmd_process_frame(const uint8_t *body, uint16_t len,
                       const uint8_t footer[2]);

#endif /* CMD_HANDLER_H */
