# Privacidad / Privacy

## English

Lodestar does not collect analytics, telemetry, account data or game ownership data, and it does not send information to the project authors.

**Update check.** Lodestar contacts github.com only when you press **Check for updates** in Settings, or when you press **Update** or **Install the panel app** after a check. Those are GET requests for the latest release and for the files you chose from it. Nothing else is sent: no identifier, no counter, no panel data. Lodestar never checks for updates on its own.

**Panel app download.** If the Lodestar panel app has never been installed on the console, the payload downloads it from github.com 15 seconds after it starts, once per start, without asking. After the app has been installed once, this stops for good, so a tile you deleted is not put back. This already happened before updates existed; it is the only other request to github.com.

**Downloads you choose.** If you paste a download link or use the browser extension, the console contacts that server directly to download the file. The remote server can see the console's IP address like any HTTP download. Lodestar does not proxy the transfer through another service.

**Local network panel.** The web panel runs on your console (port 8780) and is reachable from your local network. It can be protected by a PIN you turn on; stop Lodestar when you finish if you share the network with other people.

**No cloud storage integration.** Lodestar no longer includes Google Drive, NAS, SMB, NFS or FUSE support. It does not ask for Google credentials and does not store cloud tokens.

**Local files.** Settings, logs, transfer state, link passwords that worked and game source records are stored on the console under `/data/lodestar/` or inside the scan folder you use. Logs can include file names, title IDs, local network addresses, update steps and error messages; review them before posting them publicly.

## Español

Lodestar no recoge analíticas, telemetría, datos de cuentas ni datos de posesión de juegos, y no envía información a los autores del proyecto.

**Comprobación de actualizaciones.** Lodestar contacta con github.com solo cuando pulsas **Buscar actualizaciones** en Ajustes, o cuando pulsas **Actualizar** o **Instalar la app del panel** después de una búsqueda. Son peticiones GET de la última versión y de los archivos que eliges de ella. No se envía nada más: ningún identificador, ningún contador, ningún dato del panel. Lodestar nunca busca actualizaciones por su cuenta.

**Descarga de la app del panel.** Si la app Lodestar del panel nunca se ha instalado en la consola, el payload la descarga de github.com 15 segundos después de arrancar, una vez por arranque, sin preguntar. Cuando la app ya se ha instalado una vez, esto deja de hacerse, para que un icono que borraste no vuelva. Esto ya ocurría antes de existir las actualizaciones; es la única otra petición a github.com.

**Descargas que eliges tú.** Si pegas un enlace de descarga o usas la extensión del navegador, la consola contacta directamente con ese servidor para bajar el archivo. El servidor remoto puede ver la dirección IP de la consola como en cualquier descarga HTTP. Lodestar no pasa la transferencia por otro servicio.

**Panel en la red local.** El panel web se ejecuta en tu consola (puerto 8780) y solo es accesible desde tu red local. Puede protegerse con un PIN que activas tú; detén Lodestar al terminar si compartes la red con otras personas.

**Sin integración de nube.** Lodestar ya no incluye compatibilidad con Google Drive, NAS, SMB, NFS ni FUSE. No pide credenciales de Google ni guarda tokens de nube.

**Archivos locales.** Los ajustes, logs, estado de transferencias, contraseñas de enlaces que funcionaron y registros de origen de juegos se guardan en la consola bajo `/data/lodestar/` o dentro de la carpeta de escaneo que uses. Los logs pueden incluir nombres de archivos, IDs de juegos, direcciones de la red local, pasos de actualización y mensajes de error; revísalos antes de publicarlos.
