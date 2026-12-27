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
- No es obligatorio para que la UART1 deje de borrar errores pero es buena practica para que el registro no quede con el bit `CLR_ERR` pegado en 1 si alguna parte del codigo o un test lee `REG_UART1_CTRL` despues

> Como en el bootloader `.bss` se pone en 0 antes de `main`, esta garantizado que la variable arranca en 0.

### `flow_control()`

En este paso hay que decidir cuando bajar RTS para que no se llene y cuando subirlo, en cualquier caso es relevante la ecuacion del datasheet:

$$
L + \text{bytes que llegan entre dos decisiones} + K ≤ UART1_FIFO_DEPTH
$$

Reemplazando con los datos del hito 1:
- `UART1_FIFO_DEPTH` = 16 bytes
- `K` (bytes que pueden llegar despues de bajar RTS) = 1 (byte en curso, porque RTS se consulta al inicio de cada byte) + 2 (skid) = 3 bytes
- **Bytes que llegan entre 2 decisiones:** mientras `procesar_lento()` corre, el firmware no llama a `flow_control()` y pueden entrar 3 bytes nuevos en ese intervalo

> El *skid* es la "inercia" al frenar, osea los bytes extra que el transmisor igual alcanza a mandar despues de que se bajo RTS (por latencia, buffers/pipeline, etc.)

De esta forma:

$$
L + 3 + 3 ≤ 16 \quad \Rightarrow \quad \boxed{L ≤ 10}
$$

- Si se baja RTS cuando `level` llega a 10, en el peor caso se suman los 3 bytes que pueden entrar mientras se procesa y los 3 de skid, llegando al limite exacto de 16 sin perder bytes.
  - Si se bajara en 14, con el byte en curso y el skid se llega a 16 y habria un OVERRUN.

Ahora, si se pusiera el mismo umbral de bajada para la subida, por ejemplo bajar si `level >= 10` y subir si `level < 10`:

1. FIFO llega a `10` $\rightarrow$ baja RTS
2. Se saca 1 byte $\rightarrow$ FIFO baja a 9 $\rightarrow$ Se sube RTS
3. En cuanto el transmisor ve `rts_n` vuelve a transmitir, incluyendo el skid
4. RTS termina oscilando casi en cada byte, manteniendo el FIFO pegado al limite todo el tiempo y siendo sumamente ineficiente por las conmutaciones de RTS

Para evitar esto, nos aseguramos que umbral de salida << umbral de bajada, por ejemplo si la baja es en `level >= 10` que la subida sea en `level <= 4`, para que al bajar RTS el consumidor pueda drenar varias posiciones del FIFO antes de volver a habilitar el host.

### Test y Problema encontrado

Una vez completada la funcion, corri el test correspondiente:

```console
docker run --rm -it \
  --user "$(id -u):$(id -g)" \
  -e NOWAVE=1 \
  -v "$(pwd)":/work -w /work \
  ghcr.io/iledesma08/fw-env:latest \
  make test_flow_control
```

El resultado fue `[FAIL] el DUT nunca levanto RTS (esta listo para recibir?)` con `total clocks: 200483`. El problema es que a los 200438 clocks el bootloader todavia calcula `str_crc8()` sobre la imagen del firmware y esta imprimiendo por UART0, osea main ni siquiera tuvo chances de ejecutarse aun para cuando el transmisor se "rindió" esperando el RTS por el timeout. Si se cambia el `timeout 200000` en `test_flow_control.txt` a, por ejemplo, `timeout 600000` el test si pasa con `[ OK ] test_flow_control          PASS     clocks=2347694`.

## Hito 2: Procesador de Comandos

Para poder encarar este hito mejor, lo primero que hice fue pedirle a la IA que me armara diagramas de flujo y de secuencia para poder visualizar y entender mejor lo que se me pedía, como para tener una idea. Los vi, los comparé con la consigna y fui armando un [resumen](brief/resumen-hito2.md) de todo lo requerido.
