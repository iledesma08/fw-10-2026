/* Hito 2: procesador de comandos sobre UART1.
 *
 * Modulos en fw/app/ (listados en fw/sources.mk):
 *   - frame_parser.h/.c : FSM de recepcion, resincronizacion y envio de respuestas
 *   - cmd_handler.h/.c  : validacion de trama/bus, tabla de despacho y handlers
 *
 * Se prueba con (desde la raiz del repo):
 *      make test_main               compila este main, lo simula y corre fw/tests/main.txt
 *      make test_main VERBOSE=1     ademas imprime cada byte que pasa por UART1
 */
#include "clock.h"
#include "frame_parser.h"
#include "uart1.h"

#define SILENCE_CLOCKS 40000u

void main(void) {
  parser_ctx_t ctx;
  uint8_t b;

  REG_FW_STATUS = 0;
  uart1_init(UART1_SIM_BAUD_DIV);
  parser_reset(&ctx, ST_WAIT_HDR_0);
  uart1_set_rts(1);

  for (;;) {
    if (uart1_getc(&b)) {
      ctx.last_rx = clock_cycles();
      parser_feed(&ctx, b);
    } else if (ctx.state >= ST_READ_LEN &&
               clock_elapsed(ctx.last_rx) >
                   SILENCE_CLOCKS) { /* Trama a medias y demasiado silencio:
                                        descartar sin responder */
      parser_reset(&ctx, ST_WAIT_HDR_0);
    }
  }
}
