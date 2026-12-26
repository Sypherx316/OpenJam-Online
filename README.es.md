# OpenJam Online 2.0

[English](README.md) | **Español**

**NBA JAM: On Fire Edition en PC, con juego en línea.**

OpenJam Online es una continuación comunitaria de [OpenJam](https://github.com/GTTeancum/OpenJam),
el port nativo para PC creado por **[GTTeancum](https://github.com/GTTeancum)**. Parte de
OpenJam 1.2.1, la última versión del proyecto original.

No incluye archivos del juego. Necesitas tu propia copia de NBA JAM: On Fire Edition
(Xbox Live Arcade).

![Partida en línea entre dos jugadores](screenshots/online-match.jpg)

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

*Capturas de OpenJam Online 2.0 en Windows. Los mods que se ven son de la comunidad y no vienen
incluidos.*

## Gracias, GTTeancum

Este proyecto existe gracias a **[GTTeancum](https://github.com/GTTeancum)**, que llevó
NBA JAM: On Fire Edition al PC, hizo funcionar sus mods, lo llevó a Linux, compartió todo el
código y dio su visto bueno para que otros lo continúen. Todo lo de aquí se apoya en ese
trabajo. Si disfrutas OpenJam Online, pasa por el
[OpenJam original](https://github.com/GTTeancum/OpenJam) y dale una estrella.

## La historia

### Capítulo 1: el juego llega al PC

OpenJam se construyó con [ReXGlue](https://github.com/rexglue/rexglue-sdk): el código PowerPC
original se recompila de forma estática a C++ y se compila para x86-64. No es un emulador.

| Versión | Qué trajo |
|---|---|
| [v1.0](https://github.com/GTTeancum/OpenJam/releases/tag/v1.0) | El juego nativo en Windows, el Mod Manager, mods de PS3 con selector dentro del juego y preparación desde tu propia copia. |
| [v1.1](https://github.com/GTTeancum/OpenJam/releases/tag/v1.1) | Versión nativa de Linux, pestaña de vídeo en los ajustes del juego, partidas guardadas separadas por mod, narrador arreglado en los mods y Steam Deck mediante Proton. |
| [v1.2](https://github.com/GTTeancum/OpenJam/releases/tag/v1.2) | Vulkan por defecto, salida hasta 3840x2160 con escala 1x-3x, partidas portátiles y más mandos compatibles. |
| [v1.2.1](https://github.com/GTTeancum/OpenJam/releases/tag/v1.2.1) | Exit Game en el menú principal, opción de frecuencia de pantalla y arreglos. La última versión de OpenJam. |

### Capítulo 2: ultrawide

Sypherx316, después de esperar mucho para volver a jugar este juego, añadió una vista 21:9
opcional que abre la cámara en lugar de estirar la imagen, junto con arreglos en los ajustes de
vídeo. Se integró en OpenJam en la
[pull request #24](https://github.com/GTTeancum/OpenJam/pull/24).

### Capítulo 3: OpenJam Online

Como no habría más versiones de OpenJam, Sypherx316 pidió continuar el proyecto con juego en
línea. GTTeancum aceptó en la misma
[pull request](https://github.com/GTTeancum/OpenJam/pull/24):

> Absolutely. I'm all for someone continuing things!

## Novedades de la 2.0

- **Juego en línea** mediante el servidor de cuentas "SERVER OPENJAM".
- **Cuentas** que se crean en la web y se confirman con un código por correo. La carpeta del juego
  guarda una clave personal del juego, no tu contraseña.
- **Aviso PLAY ONLINE** en **NBA JAM Mod Manager Online** (Windows y Linux): abre la página web y copia tu
  `openjam_online.ini` a la carpeta del juego y a cada mod instalado.
- **Amigos, invitaciones y salas** dentro del juego: F8, o RB+X con mando en el menú principal.
- **Chat de voz**: F10, o Back + clic del stick derecho.
- **Road Trip cooperativo en línea** (experimental).
- **Mods en línea**: el Mod Manager le pone al mod activo su configuración en línea. Todos deben
  usar el mismo mod, o ninguno.
- **Ultrawide** solo se activa en pantallas anchas (proporción 2.2 o más). En las demás el juego
  se queda en 16:9, aunque la opción esté encendida.
- **ReXGlue v0.13.1** (el original usaba v0.10.0).
- **AppImage para Linux** con Mod Manager gráfico (necesita glibc 2.38 o superior y un driver
  Vulkan). Aún no se ha probado en una Steam Deck.
- Incluye el **código del servidor**, para que cualquiera pueda montar el suyo.

## Para jugar

1. Descarga el paquete de Windows o Linux desde Releases y sigue su `README.txt`.
2. Para jugar en línea, abre <https://23.94.131.169/web>, crea tu cuenta y descarga
   `openjam_online.ini` en la carpeta del juego.

Sin ese archivo el juego no usa la red.

## Cómo jugar en línea

1. **Invita a un amigo.** Abre el panel de amigos (F8, o RB+X en el menú principal), agrégalo,
   selecciona su nombre y pulsa A o Enter.
2. **Aceptar.** Tu amigo recibe un aviso, abre el panel (RB+X o F8) y acepta.
3. **Elijan equipo** y jueguen. Cada jugador necesita su propia cuenta.
4. **Salas** de hasta 8 jugadores, con chat de texto. Con mando se escribe en el teclado en
   pantalla.
5. **Mods:** todos deben usar el mismo, o ninguno. LT+Y en el menú principal abre la lista.

## Idioma

El texto que añade OpenJam Online (panel de amigos, invitaciones, lista de mods, avisos y el Mod Manager)
sale en español si tu sistema está en español, y en inglés en cualquier otro caso. La página de cuentas sigue
el idioma de tu navegador. Con `OPENJAM_LANG=es` u `OPENJAM_LANG=en` puedes elegirlo tú. Los menús originales
del juego siguen en inglés.

## Brillo y color

Dos variables de entorno cambian la imagen:

| Variable | Valores | Qué hace |
|---|---|---|
| `OPENJAM_GAMMA` | 0 a 3 | Brillo (tipo de pantalla que se le informa al juego). |
| `OPENJAM_INTENSIDAD` | 0 a 10 | Colores más intensos; en 0 la imagen queda como la manda el juego. |

Lo que se compile con este código usa brillo 1 y color 3 por defecto.

## Steam Deck

La Deck usa SteamOS, que es Linux, así que corresponde el paquete de **Linux**. **Aún no se ha
probado en una Steam Deck**; los informes son bienvenidos.

1. Mantén el botón de encendido y elige **Switch to Desktop**.
2. Descomprime el paquete de Linux en una carpeta propia, por ejemplo `/home/deck/Games/OpenJam`.
3. Clic derecho en el `.AppImage`, **Properties > Permissions**, y permite ejecutarlo como
   programa.
4. Ábrelo una vez. Crea una carpeta `NBA JAM` a su lado.
5. Copia tu archivo del juego (unos 850 MB, sin extensión) en esa carpeta y vuelve a abrir el
   AppImage. En **NBA JAM Mod Manager Online**, pulsa **Desempaquetar** y después **Jugar**. El trackpad
   derecho funciona como ratón.
6. Para jugar desde el modo Gaming: en Steam, **Games > Add a Non-Steam Game to My Library**,
   busca el `.AppImage` y agrégalo.
7. Para volver a abrir el Mod Manager, ejecuta el AppImage con `--manager`, o añade `--manager`
   un momento a las opciones de lanzamiento en Steam.

Para jugar en línea, crea tu cuenta en el navegador del modo Escritorio y pon
`openjam_online.ini` en la carpeta `NBA JAM`.

La pantalla de la Deck es de 1280x800, así que el ultrawide queda apagado.

## Preguntas frecuentes

**¿De dónde saco el juego?** No viene incluido y nadie aquí puede enviártelo. Necesitas tu propia
copia de Xbox Live Arcade: un archivo de unos 850 MB sin extensión.

**¿De dónde saco los mods?** No vienen incluidos. Los hace la comunidad de mods de PS3.

**Windows dice que protegió mi PC.** Los programas no están firmados. Pulsa **More info** y
después **Run anyway**. Puedes comprobar la descarga con su archivo `.sha256`.

**El juego no se conecta.** Revisa que `openjam_online.ini` esté junto al programa del juego
(Linux: dentro de la carpeta `NBA JAM`) y que se llame exactamente así. Si descargas uno nuevo
desde la web, el anterior deja de funcionar.

**No me llegó el correo de registro.** Mira en la carpeta de spam.

**¿Por qué hay palabras en español en `openjam_online.ini`?** `usuario` y `clave` son parte de cómo
el juego habla con el servidor; no les cambies el nombre.

**No logramos unirnos.** Cada jugador necesita su cuenta y el mismo mod (o ninguno).

**Algo falló.** Adjunta a tu informe el archivo más nuevo de `logs/` (y `crash_stack.txt` si
existe), e indica tu sistema y tarjeta gráfica. Quita tu `openjam_online.ini`: no lo compartas
nunca.

## Límites conocidos

El juego en línea es **experimental**. Se ha probado entre pocas máquinas.

- De vez en cuando una desincronización puede terminar una partida; no se conoce la causa.
- El Road Trip cooperativo no ha tenido una prueba larga.
- Linux se ha probado mucho menos que Windows. El paquete arranca, conecta, muestra el panel de
  amigos y la lista de mods en Batocera, pero no se ha probado una partida en línea completa.
- No se ha confirmado que el chat de voz lleve sonido entre dos máquinas.
- Mientras no se actualice el servidor público, algunos de sus mensajes salen en español para todos.
- Los menús y la narración originales del juego están en inglés.
- El ultrawide se jugó en una pantalla de 3440x1440; la detección automática posterior no se ha
  probado en una.

## Compilar y montar un servidor

Estos documentos están en inglés.

- [BUILD.md](BUILD.md): compilar el port para Windows y Linux.
- [server/INTERNET.md](server/INTERNET.md): montar tu propio servidor.
- [openjam/BUILDING.md](openjam/BUILDING.md) y [openjam/README.md](openjam/README.md): la
  documentación original de OpenJam.

## Créditos

- **[GTTeancum](https://github.com/GTTeancum)**: autoría de OpenJam, el port sobre el que se
  sostiene este proyecto.
- **[Sypherx316](https://github.com/Sypherx316)**: ultrawide y OpenJam Online.
- **[ReXGlue](https://github.com/rexglue/rexglue-sdk)**: el SDK de recompilación.
- **johnz1** y la comunidad de mods de PS3: los mods que mantienen vivo el juego.

Sin afiliación ni respaldo de EA, la NBA o Microsoft. Con fines de preservación y aprendizaje.
