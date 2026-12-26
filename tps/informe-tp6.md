# TP6: UART1 y Procesador de Comandos

**Autor:** Ignacio Ledesma

## Hito 0: Checks del TP5

El primer paso para encarar este TP es verificar que todo lo del TP anterior este bien implementado ya que el TP6 depende de eso. Para ello corrí los dos tests usando una imagen de docker que armé y que contiene las dependencias necesarias sin tener que compilarlas:

```console
docker run --rm -it \
  --user "$(id -u):$(id -g)" \
  -e NOWAVE=1 \
  -v "$(pwd)":/work -w /work \
  ghcr.io/iledesma08/fw-env:latest \
  make test_uart_serial \
  make test_drivers
```

En ambos casos, se obtuvo `RESULT: PASS`, asi que no faltan archivos y todo cumple lo solicitado, por lo tanto se puede avanzar con el resto de Hitos.

## Hito 1: Control de Flujo

RTS (Request To Send) es una señal de flujo que va del receptor hacia el transmisor para avisarle si puede seguir mandando bytes. Según el datasheet, en esta plataforma se distingue lo siguiente:

- Se controla con el bit 0 de `REG_UART1_CTRL`

- `rts_n` es la línea física, la cual es activa por bajo, por lo tanto:
  - `RTS = 1` pone `rts_n = 0` (listo para recibir)
  - `RTS = 0` pone `rts_n = 1` (hay que frenar)
  - En reset arranca `RTS = 0` asi que el host no envía hasta que el firmware habilita

La idea es bajar el RTS porque puede darse el caso en el que el receptor (firmware) se demora consumiendo y la FIFO RX de UART1 se llena, por lo que los bytes siguientes se pierden. Justamente esto coincide con el desacople **productor-consumidor** del patrón Queuing: cuando el buffer no alcanza para absorber la diferencia de velocidad, hay que frenar al productor.

- Nuevamente, según el datasheet, en esta UART el control de flujo es manual y por eso el objetivo de este hito es implementar `uart1_set_rts()` en UART1 y llamarla desde `flow_control()` en el test mirando `uart1_rx_level()`

> Si bien se controla con el bit 0 de `REG_UART1_CTRL`, segun el datasheet, antes de la primera escritura el valor leido no esta garantizado y escribir CTRL pisa ambos bits (`RTS` y `CLR_ERROR`), por eso conviene llevar el estado de `RTS` en una variable del firmware y no confiar en leer `CTRL` (que despues me di cuenta que esa es la funcion de `rts_on` en el test)

### `uart1_set_rts(int ready)`

Para implementar esta funcion use un ternario para normalizar cualquier `ready` a un unico valor de bit (0b01 o 0b00), dado que en C cualquier valor que no es 0 es verdadero, asi que puede pisarse `CLR_ERROR` o escribir un valor inesperado en el registro si no se implementa bien.

Por otro lado, como al escribir `REG_UART1_CTRL` se reemplazan los dos bits segun el datasheet, eso hace necesario que para limpiar errores sin alterar RTS hay que saber el estado en el que estaba RTS, pero antes de la primera escritura el valor leido de `REG_UART1_CTRL` no esta garantizado, por lo que podria devolver basura. Para solucionar esto se declara una variable global privada al driver (static):

- De esta forma, `uart1_clear_errors` nunca depende de un valor indeterminado del registro (que si, por ejemplo, leyera un 1 en el bit 0, habilitaria RTS antes de que el firmware este listo).
- Cada vez que cambie RTS con `uart1_set_rts`, la variable queda sincronizada y `uart1_clear_errors` limpia `OVERRUN` y `FRAME_ERR` manteniendo intacto el RTS actual

> Como en el bootloader `.bss` se pone en 0 antes de `main`, esta garantizado que la variable arranca en 0.


