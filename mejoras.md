# Mejoras de MacAPE

Registro de las mejoras hechas sobre TuxAPE para adaptarlo a macOS.

## Port nativo y marca MacAPE

- Bundle macOS (`MacAPE.app`) con firma ad-hoc, empaquetado `.zip`/`.dmg` y automatización de firma Developer ID/notarización.
- Nombre, recursos Qt, catálogos de traducción, iconos, splash y textos renombrados a MacAPE.
- Traducción al español de la interfaz y de los textos nuevos.
- Icono de aplicación en el Dock y arte de arranque propios de MacAPE.

## Interfaz macOS

- Barra de herramientas nativa movida al lado izquierdo, con iconos de estilo Ajustes.
- Iconos de la barra ampliados a 28 px.
- Ajustes rediseñados al estilo de Ajustes del Sistema de macOS: secciones con iconos, tarjetas, más anchos y espaciados.
- Interruptores nativos estilo macOS para las casillas, con etiqueta a la izquierda y interruptor a la derecha.
- Barras de desplazamiento superpuestas nativas de macOS.
- Botones de Ajustes y Auto-Type sin iconos, estilo macOS.
- Retirado el icono Lucide de Reset y sustituido por `18-reset.png` del set de la barra, sin halo blanco y con el mismo fondo que el resto.
- Iconos de línea Lucide en la Library, incluidos chips CPC y CPC+.

## Configuración y archivos de usuario

- Ficheros de configuración renombrados a `MacAPE.ini`, `MacAPE.kbd` y `.macape-version`, con migración automática desde los antiguos `TuxAPE.*`.
- Carpeta de usuario en macOS movida de `~/Library/Application Support/MacAPE` a `~/MacAPE`, con migración automática de todo el contenido al arrancar.
- Variables de entorno renombradas a `MACAPE_ROM_DIR`, `MACAPE_USER_ROM_DIR` y `MACAPE_PROFILE_DIR`.
- Selector de carpeta de ROMs en Ajustes ▸ Memoria, con opción de cambiarla y guardado en `[ROMS] Folder`.
- Primer arranque sin ROMs: ventana modal que pide la carpeta de ROMs, valida `OS6128.ROM`, `BASIC1-1.ROM` y `AMSDOS.ROM`, la guarda y arranca; cancelar sale limpiamente.
- Build de desarrollo lee las ROMs de `~/MacAPE/roms` cuando no hay `ROM/` ni `roms/` junto al programa; eliminado el symlink que apuntaba a la carpeta de WinAPE.
- README actualizado con las nuevas rutas y variables.

## Emulación e interfaz de vídeo

- Eliminada la pequeña muesca negra en la última fila del borde azul del modo Whole Raster: la línea parcial de VSYNC se pinta negra en la vista, sin tocar el core.

## Pruebas

- Suite de pruebas ampliada y actualizada para configuración, ROMs y variables nuevas; 79/79 tests en verde.
