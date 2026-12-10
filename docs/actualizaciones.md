# Actualizar Lodestar desde el panel

Lodestar puede actualizarse desde la última versión publicada en GitHub, sin FTP. Nada se comprueba
por su cuenta: la consola contacta con GitHub solo cuando pulsas un botón.

## Actualizar

1. Abre el panel en `http://<IP de la consola>:8780` y entra en **Ajustes**.
2. Pulsa **Buscar actualizaciones**.
3. Si hay una versión nueva, el panel dice **Versión X disponible**. Pulsa **Actualizar**.
   - El payload nuevo (`lodestar-ps4.bin`) se descarga junto al archivo que la consola está ejecutando.
   - Su SHA-256 se comprueba contra el `SHA256SUMS` de la versión. Si no coincide, si la descarga se
     corta o si el archivo es demasiado corto, se mantiene tu archivo actual y el panel dice por qué.
   - El archivo nuevo sustituye al anterior de un solo paso, así que siempre hay un payload que funciona.
4. El panel dice **Actualizado a X. Reinicia la consola (o recarga el payload) para usarlo.** El payload
   que está en marcha no se cambia mientras funciona.
5. Si la versión trae también la app Lodestar del panel, el panel ofrece **Instalar la app del panel**
   como un paso aparte. Pregunta antes de descargar nada. Después la app pasa a la cola del instalador
   de la consola, igual que **Enviar e instalar**; el log muestra sus pasos.

Si el panel no encuentra el archivo que ejecuta la consola (por ejemplo, si el payload es un ELF),
usa `/data/payloads/lodestar-ps4.bin` y lo dice.

Todo lo que se contacta: [PRIVACY.md](../PRIVACY.md). Reglas en las que se apoya:
[specs/updates.md](../specs/updates.md).

## Comprobar una versión a mano

Cada versión tiene un archivo `SHA256SUMS` con el SHA-256 de `lodestar-ps4.bin` y de `lodestar-panel.pkg`,
que escribe el flujo de publicación (`.github/workflows/build.yml`) a partir de los mismos archivos que sube:

```sh
sha256sum -c SHA256SUMS      # Linux; en macOS: shasum -a 256 -c SHA256SUMS
```

El panel solo ofrece una versión que tenga `lodestar-ps4.bin` y `SHA256SUMS`.
