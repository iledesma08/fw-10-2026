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
