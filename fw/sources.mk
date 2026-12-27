# Fuentes que se compilan junto con el programa (main de app/ o de tests/)
#
# Sumen aca los .c de sus drivers, uno por linea, por ejemplo:
#   SRC += drivers/src/led.c
# (los .h van en drivers/inc/ y los .c en drivers/src/)

SRC += drivers/src/adc.c
SRC += drivers/src/dma.c
SRC += drivers/src/led.c
SRC += drivers/src/uart.c
SRC += drivers/src/uart1.c
SRC += lib/src/strutils.c
SRC += app/frame_parser.c
SRC += app/cmd_handler.c