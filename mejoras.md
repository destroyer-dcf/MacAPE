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

## Soporte MCP (fases 1 y 2)

- Ajuste **Permitir automatización local (MCP)** en Ajustes ▸ General, desactivado por defecto; se guarda en `[MCP] Enabled` de `MacAPE.ini` y arranca o para el servidor sin reiniciar.
- Servidor local en la app con `QLocalServer` sobre socket Unix solo del usuario (`MACAPE_MCP_SOCKET` o `macape-<uid>.sock` en temporal), permisos `0600`; sin HTTP ni puertos de red.
- Protocolo JSON-RPC 2.0 MCP por líneas: `initialize` (negocia la versión entre 2024-11-05, 2025-03-26 y 2025-06-18; cualquier otra cae a la última), `notifications/initialized`, `ping`, `tools/list` y `tools/call`, con errores estándar (`-32700`, `-32600`, `-32601`, `-32602`) y anotaciones `readOnlyHint`/`destructiveHint`/`idempotentHint`.
- Validación estricta de argumentos contra el esquema JSON de cada herramienta (tipos, obligatorios, enums, mínimos/máximos, claves desconocidas rechazadas) con error `-32602`; al apagar MCP se cierran también los clientes conectados.
- 76 herramientas de fase 1: estado de máquina, reset/pausa/paso/paso sobre/run-to/velocidad/turbo/Multiface, captura PNG y texto de pantalla, Auto-Type, teclas CPC, ratón AMX, discos y ficheros CP/M (crear, insertar, expulsar, guardar, formatear, flip, swap, listar/leer/escribir/borrar/renombrar/atributos), cinta (insertar, expulsar, control, bloques, grabar CDT), snapshots y sesiones, depurador (registros, memoria, desensamblado, símbolos, breakpoints de código/memoria/IO, espera hasta parada y paso) y ensamblador (abrir, editar, guardar, ensamblar, ejecutar, resultado, cerrar, opciones); `assembler_assemble` y `assembler_run` aceptan `index` de pestaña.
- Puente stdio `macape-mcp` en `MacAPE.app/Contents/MacOS/macape-mcp`, con `QtNetwork` empaquetado, rpath en todos los ejecutables y errores claros si la app no está escuchando.
- 47 herramientas de fase 2 (total 123):
  - Expansiones/cartuchos: `cartridge_insert`, `cartridge_eject`, `machine_configure` (modelo, RAM, ROMs, Multiface, tarjetas), `c4cpc_config`, `dandanator_config`, `xmem_write_roms`, `xmem_flash_info`, `gotek_status`, `gotek_set_drive`, `gotek_set_key`, `gotek_press`.
  - Gráficos: `graphics_view` (PNG + metadatos), `graphics_set_view`, `graphics_select`, `graphics_selection` (PNG/texto/bytes), `graphics_mark_as_data`, `graphics_mark_data_clear`.
  - Librería: `library_search` (consulta, tipos, máquina, categoría, orden, límite), `library_categories`, `library_insert` (título/ruta, unidad), `library_set_folders`.
  - Grabaciones/medios: `recording_start`/`recording_stop` (WAV/YM/AVI), `screenshot_save`, `thumbnail_save` (reemplazar/añadir).
  - Impresora/DMP2000: `printer_get_output`, `printer_clear_output`, `printer_set_mode`, `dmp2000_status`, `dmp2000_paper`, `printer_export_pdf`, `dmp2000_button`; la salida de ensamblador se conserva para MCP aunque la ventana la muestre.
  - Ajustes/perfiles: `settings_get`, `settings_update` (claves seguras de vídeo, sonido, entrada, capturas, ensamblador y depurador), `profiles_list`, `profile_load` (mantiene MCP activo), `profile_save` (partes elegibles).
  - Diagnóstico: `crtc_registers`, `asic_registers`, `fdc_status`, `fdc_log`, `timers_list`, `timers_clear`, `memory_search`, `memory_compare`, `memory_mark_data`.
  - Plugins: `plugins_list` (solo lectura/estado).
- `session_play` y `library_insert` reconocen sesiones WinAPE, resolviendo ROMs/cartucho/discos sin diálogos modales y devolviendo los elementos que faltan; `applySettings` admite modo silencioso para MCP y se añadieron variantes sin diálogo de cartuchos, C4CPC y sesiones WinAPE.
- Traducciones es/fr de los textos nuevos; pruebas `tests/mcp.cpp` (servidor y puente stdio), `tests/mcp_exhaustive.cpp` (protocolo, las 123 herramientas, errores de validación, estado, desconexión, WinAPE y puente sin app) y `tests/mcp_e2e.cpp` (app real + puente stdio; usa `MACAPE_REAL_ROMS_DIR`/`MACAPE_REAL_DSK_DIR` o `Downloads/ROMS` y `Downloads/DSK` si existen para cartuchos Plus, librería y DSK reales; si no, omite esa parte).
- Pruebas exhaustivas MCP y correcciones: negociación de versión, `-32600` para JSON válido no objeto, cierre de clientes al parar, validación de esquema, carreras de `tap` en teclas, rangos de registros, filtro IO, `pass_count` negativo, guardado de disco de solo lectura, rutas vacías, `session_play` durante grabación, `seek_block` fuera de rango, usuarios CP/M 0-15, errores de almacenamiento del ensamblador y selección de pestaña al ensamblar/ejecutar.
- Empaquetado macOS verificado con `macape-mcp` dentro de `Contents/MacOS` y `QtNetwork` resuelto por `@loader_path`/`@rpath`.

## Pruebas

- Suite de pruebas ampliada y actualizada para configuración, ROMs, variables nuevas y MCP; 82/82 tests en verde (con los omitidos habituales por falta de ROMs de test).
