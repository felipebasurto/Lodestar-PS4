# Sonda unionfs (issue #44)

[In English](README.md)

Un payload independiente de un solo uso que responde una sola pregunta: **¿el kernel
9.00 de la PS4 acepta montajes `unionfs`?** Si los acepta, Lodestar podría apilar una
capa escribible sobre los archivos de un juego en vez de copiarlos — eso es lo que el
issue #44 necesita saber.

La sonda es deliberadamente independiente del daemon: no forma parte del payload de
las releases y no cambia nada en la consola más allá de su propia carpeta de trabajo.

## Qué hace

1. Crea `/data/lodestar-probe/` con dos capas de prueba: `lower/` (con `lower.txt` y
   `shared.txt` que dice "shared: from lower") y `upper/` (con `upper.txt` y
   `shared.txt` que dice "shared: from upper").
2. **Variante con opciones**: `nmount` con fstype `unionfs` cubriendo `lower/`, capa
   superior `upper/`, opciones `copymode=transparent` + `notime`. Anota el código de
   retorno y el errno. Si monta, lista el directorio combinado (deberían aparecer
   `upper.txt` y `lower.txt`), lee `shared.txt` (debería ganar la copia de la capa
   superior) y desmonta.
3. **Variante sin opciones**: el mismo montaje sin ninguna opción, anotando el errno,
   verificando el listado y desmontando.
4. **Paso con juego, solo si el paso 2 o 3 funcionó** y hay un juego en marcha (una
   entrada `-app0` bajo `/mnt/sandbox/pfsmnt/` en la tabla de montajes; la propia app
   del panel de Lodestar no cuenta): apila unionfs sobre ese `-app0` con `upper/`
   como capa superior, comprueba que `upper.txt` aparece en el listado combinado y
   desmonta inmediatamente. El árbol del juego solo se lista — nunca se escribe en
   él, y la capa del sistema no se toca.
5. Escribe cada paso, errno y listado en `/data/lodestar-probe/result.txt` y muestra
   un único aviso emergente en inglés y español con el veredicto.

## Seguridad

- Archivos de trabajo solo bajo `/data/lodestar-probe/`; la sonda no escribe en
  ningún otro sitio.
- Todo montaje que hace se desmonta antes de que el payload termine, y después se
  comprueba que el tipo de sistema de archivos original queda restaurado.
- Los directorios del juego solo se leen (listado), nunca se escriben. Cualquier
  copia hacia arriba que hiciera unionfs iría a `upper/`, que es la propia carpeta de
  trabajo de la sonda.
- La sonda nunca sale por el `exit()` de libc; vuelve de `main()` igual que
  `benchdisk`.

## Compilar

```sh
bash tools/unionfs-probe/build.sh
```

Produce `build/unionfs-probe.bin` (cargador binboot + ELF, el mismo empaquetado que
benchdisk). Define `PS4_PAYLOAD_SDK` si el SDK no está en `build/sdk-local`.

## Ejecutar

Envía `build/unionfs-probe.bin` a la consola con el cargador de payloads habitual
(binloader, GoldHEN o el que uses para el propio Lodestar). Se ejecuta una vez y
termina. Después lee:

```
/data/lodestar-probe/result.txt
```

## Cómo leer result.txt

- `variant-opts nmount ... errno=0` (o `variant-plain`) — el montaje fue aceptado;
  unionfs funciona en este kernel.
- `errno=45` (`Operation not supported`) o valores de la familia `errno=78`/`ENODEV` —
  el kernel rechaza unionfs; el errno dice cómo.
- `mounted fstype=unionfs` junto a `has upper.txt=1 lower.txt=1` — la combinación de
  capas funciona.
- `shared.txt content="shared: from upper"` — la capa superior tapa a la inferior,
  que es el comportamiento que el issue #44 necesita.
- líneas `game ...` — si el mismo montaje funciona sobre el sandbox `-app0` de un
  juego en marcha, y `after-unmount fstype=` confirmando que el montaje original
  queda restaurado.

Pega el archivo en el issue #44 (o adjúntalo) para que la decisión se tome con
evidencia.
