# OpenJam Online 2.0

[![descargas](https://img.shields.io/github/downloads/Sypherx316/OpenJam-Online/total?label=descargas)](https://github.com/Sypherx316/OpenJam-Online/releases)

[English](README.md) | **Español**

**NBA JAM: On Fire Edition en PC, con juego en línea.**

Una continuación comunitaria de [OpenJam](https://github.com/GTTeancum/OpenJam), de
**[GTTeancum](https://github.com/GTTeancum)**. Todo lo que necesitas para instalar y jugar está en
esta página.

![Partida en línea entre dos jugadores](screenshots/online-match.jpg)

## Qué necesitas

- Una PC con **Windows 10 u 11 (64 bits)** o Linux, y una tarjeta gráfica con controlador Vulkan.
- **Tu propia copia de NBA JAM: On Fire Edition** de Xbox Live Arcade: un solo archivo de unos
  850 MB, con un nombre largo de números y letras y **sin extensión**. No incluye archivos del
  juego.
- Unos 2 GB libres, más unos 850 MB por cada mod.

No hay que instalar nada más, ni hace falta el OpenJam original.

# PlayStation 5 (homebrew): [openjam-online-ps5](https://github.com/Sypherx316/openjam-online-ps5)

**[Descargar NbaJam-online-Ps5.zip](https://github.com/Sypherx316/OpenJam-Online/raw/main/ps5/NbaJam-online-Ps5.zip)** (PS5 con jailbreak; la instalación está en INSTALACION.txt dentro del ZIP).

## Instalar en Windows

1. **[Descarga OpenJam-Online-2.0-win64.zip](https://github.com/Sypherx316/OpenJam-Online/releases/download/v2.0/OpenJam-Online-2.0-win64.zip)**
2. Clic derecho en el zip, **Extraer todo**, y elige una carpeta nueva como `C:\Games\NBA JAM`. No
   uses `Archivos de programa`: Windows no deja que el juego escriba ahí.
3. Copia tu archivo del juego a la carpeta raíz, donde ves `NBA JAM Mod Manager Online.exe`.
4. Abre **`NBA JAM Mod Manager Online.exe`** y pulsa **Unpack it**.
5. Pulsa **Play**.

Si Windows dice que protegió tu PC, pulsa **Más información** y luego **Ejecutar de todas formas**:
los programas no están firmados.

El juego abre en una ventana. Se recomienda un control. La pantalla completa y la resolución están
en **Options > Settings > Video**.

## Instalar en Linux

1. **[Descarga OpenJam-Online-2.0-linux-x86_64.zip](https://github.com/Sypherx316/OpenJam-Online/releases/download/v2.0/OpenJam-Online-2.0-linux-x86_64.zip)**
   y descomprímelo en una carpeta propia.
2. Clic derecho en el `.AppImage`, **Propiedades > Permisos** y permite ejecutarlo como programa.
3. Ábrelo una vez. Crea a su lado una carpeta llamada `NBA JAM`.
4. Copia tu archivo del juego a `NBA JAM` y abre otra vez el AppImage.
5. Pulsa **Unpack it** y luego **Play**.

Necesita glibc 2.38 o más nuevo. Si no arranca, ábrelo con `--appimage-extract-and-run`. Después de
desempacar, abre el juego directamente; con `--manager` abre el Mod Manager.

**Steam Deck** (aún no probado en una Deck): haz estos pasos en el modo Escritorio y luego, en
Steam, elige **Games > Add a Non-Steam Game** y busca el `.AppImage`.

## Jugar en línea

1. En el Mod Manager, pulsa el aviso **PLAY ONLINE** y luego **REGISTER**. Se abre la página web
   (<https://23.94.131.169/web>).
2. Crea tu cuenta y escribe el código que te llega por correo (revisa el correo no deseado).
3. Inicia sesión y pulsa **Download openjam_online.ini**.
4. Vuelve al Mod Manager, pulsa **Choose my openjam_online.ini** y elige ese archivo. Se copia al
   juego y a cada mod.
5. Abre el juego.

No compartas `openjam_online.ini`: lleva tu clave personal.

### Invitar a un amigo

1. En el menú principal del juego, pulsa **X** en el control (o **F8** en el teclado).
2. Agrega a tu amigo, selecciona su nombre y pulsa **A** o **Enter** para invitarlo.
3. Tu amigo abre el mismo panel y acepta.
4. Escojan equipos y a jugar.

Cada jugador necesita su propia cuenta, y los dos deben usar el mismo mod (o ninguno). Las
**salas** admiten hasta 8 jugadores, con chat de texto. **Voz** (experimental): **F10**, o **Back +
clic del stick derecho**.

## Mods (opcional)

Los mods no vienen incluidos. Son archivos `.pkg`, normalmente en dos partes (`Part_1` y `Part_2`):
deja las dos en la misma carpeta, pulsa **Install a mod** y elige cualquiera. En el menú principal
del juego, pulsa **Y** (Triángulo, o F9) para elegir mod.

Para pasar más adelante a una versión nueva de OpenJam Online, pulsa **Update** en el Mod Manager.
Se conservan tu juego, mods, partidas guardadas y ajustes.

## Qué cambió respecto a OpenJam 1.2.1

**Nuevo**

- Juego en línea con cuentas, amigos, invitaciones y salas con chat
- Chat de voz y Road Trip cooperativo en línea (ambos experimentales)
- Aviso PLAY ONLINE y botón Update en el Mod Manager
- Controles de teclado y ratón, con pantalla de ayuda en F1
- Ultrawide 21:9 opcional, en pantallas anchas
- Los textos nuevos del online, en inglés y español
- Paquete nativo para Linux (AppImage)
- Código del servidor, para que cualquiera monte el suyo

**Mejorado**

- ReXGlue actualizado de 0.10.0 a 0.13.1
- Mejor brillo y color de fábrica
- La lista de mods se abre solo con **Y** (antes LT+Y) o F9
- El título de la ventana muestra los FPS

**Quitado**

- La opción Refresh Rate de los ajustes de video

## Capturas

| Invitar a un amigo | Enfrentamiento en línea |
|---|---|
| ![Invitación para jugar](screenshots/invite.jpg) | ![Pantalla del enfrentamiento](screenshots/matchup.jpg) |

| Panel de amigos (F8) | Mod Manager con PLAY ONLINE |
|---|---|
| ![Panel de amigos](screenshots/friends-panel.jpg) | ![Mod Manager con el aviso PLAY ONLINE](screenshots/mod-manager-online.png) |

| Sala con chat | Teclado para jugar con mando |
|---|---|
| ![Sala con dos jugadores y su chat](screenshots/room.png) | ![Teclado en pantalla](screenshots/chat-keyboard.png) |

![Partida en pantalla ultrawide](screenshots/match-ultrawide.jpg)

*Los mods que se ven son de la comunidad y no vienen incluidos.*

## Problemas

- **El juego no se conecta:** revisa que `openjam_online.ini` esté junto al programa del juego
  (Linux: dentro de `NBA JAM`) y que se llame exactamente así. Si descargas uno nuevo, el anterior
  deja de funcionar. No cambies las palabras de dentro (`usuario`, `clave`).
- **Algo falló:** repórtalo con el archivo más nuevo de `logs/`, tu sistema y tu tarjeta gráfica.
  Nunca incluyas `openjam_online.ini`.

## Límites conocidos

El juego en línea es **experimental** y se ha probado entre pocas máquinas.

- De vez en cuando una desincronización puede terminar una partida; no se conoce la causa.
- El Road Trip cooperativo y el chat de voz se han probado poco.
- En Linux no se ha probado una partida en línea completa.
- Algunos mensajes del servidor público salen todavía en español.
- Los menús y la narración originales del juego están en inglés.

## Ajustes extra

Variables de entorno, por si quieres cambiar lo que viene de fábrica:

| Variable | Valores | Qué hace |
|---|---|---|
| `OPENJAM_LANG` | `en` o `es` | Idioma del texto que añade OpenJam Online. |
| `OPENJAM_GAMMA` | 0 a 3 | Brillo (de fábrica 1). |
| `OPENJAM_INTENSIDAD` | 0 a 10 | Intensidad del color (de fábrica 3). |

## La historia y los créditos

**[GTTeancum](https://github.com/GTTeancum)** llevó NBA JAM: On Fire Edition al PC, hizo funcionar
sus mods, lo llevó a Linux y compartió todo el código. No es un emulador: el código del juego se
recompila para correr de forma nativa. Sypherx316 añadió el ultrawide a ese proyecto
([pull request #24](https://github.com/GTTeancum/OpenJam/pull/24)) y después pidió continuarlo con
juego en línea. GTTeancum contestó:

> Absolutely. I'm all for someone continuing things!

Si disfrutas OpenJam Online, pasa por el [OpenJam original](https://github.com/GTTeancum/OpenJam) y
dale una estrella.

- **GTTeancum**: autoría de OpenJam, el port sobre el que se sostiene este proyecto.
- **[Sypherx316](https://github.com/Sypherx316)**: ultrawide y OpenJam Online.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**: el SDK de recompilación.
- **johnz1** y la comunidad de mods de PS3: los mods que mantienen vivo el juego.

**Para programadores** (en inglés): [compilar el juego](BUILD.md) o
[montar tu propio servidor](server/INTERNET.md).

Sin afiliación ni respaldo de EA, la NBA o Microsoft. Con fines de preservación y aprendizaje.
