# MCAdmin

Panel TUI para administrar un servidor de Minecraft desde macOS. Está construido con Blood y utiliza un backend FFI en C con `ncurses` para gestionar la terminal y el proceso Java del servidor.

## Características

- Inicia y reinicia `server.jar`.
- Detiene el servidor mediante el comando `stop`.
- Envía comandos directamente a la consola del servidor.
- Muestra los logs en tiempo real.
- Detecta jugadores conectados y muestra sus entradas y salidas.
- Indica los estados `Offline`, `Iniciando`, `En línea`, `Pausado` y `Apagando`.
- Permite navegar por el historial de consola.
- Configura la memoria RAM y los argumentos JVM.
- Incluye una prueba local con el jugador ficticio `FantasmaBot`.
- Muestra CPU, RAM, PID y tiempo de ejecución.
- Soporta colores ANSI, códigos de color de Minecraft y entrada de ratón.

## Requisitos

- macOS.
- Blood instalado.
- Java disponible en el `PATH`.
- `ncurses` disponible para el enlace nativo.
- Un archivo `server.jar` en la carpeta desde la que se ejecute MCAdmin.
- Una terminal interactiva de al menos `40 × 10`.

Con una terminal de `106 × 20` o superior se muestra el panel lateral con las métricas detalladas del servidor y del sistema.

## Instalación y ejecución

Clona el repositorio, coloca `server.jar` en la carpeta de ejecución y ejecuta las comprobaciones del proyecto:

```bash
blood check
blood test
```

Después, ejecuta el paquete con el comando de ejecución de Blood en la carpeta del proyecto. MCAdmin buscará `server.jar` en el directorio de trabajo actual, no en una ruta fija.

## Controles

| Tecla | Acción |
| --- | --- |
| `F1` | Iniciar o reiniciar el servidor |
| `F2` | Detener el servidor |
| `F3` | Alternar el modo de rueda/selección |
| `F4` | Ejecutar la prueba de jugadores |
| `F5` | Cambiar la memoria RAM |
| `F6` | Configurar argumentos JVM |
| `Esc` | Cancelar el modo actual |
| `Enter` | Enviar un comando o confirmar una configuración |
| `Q` | Salir |
| `Ctrl+C` | Salir |
| `↑` / `↓` | Desplazarse por el historial |
| `PgUp` / `PgDn` | Avanzar o retroceder varias líneas |
| `Home` / `End` | Ir al inicio o volver al modo directo |

## Configuración

La memoria inicial es de `2 GB`. Al iniciar el servidor, MCAdmin construye una ejecución equivalente a:

```text
java -Xms<ram>G -Xmx<ram>G <argumentos-JVM> -jar server.jar nogui
```

Los argumentos JVM se pueden introducir desde `F6`. Las comillas y los escapes se separan sin invocar un shell.

## Estructura del proyecto

- `package.blood`: nombre, versión `0.1.0`, punto de entrada y enlace FFI.
- `main.blood`: lógica del panel, estado del servidor, historial, jugadores y pruebas.
- `mac.c`: integración con `ncurses`, terminal, proceso Java, entrada/salida y métricas de macOS.
- `AGENTS.md`: comandos y directrices de desarrollo del proyecto.

## Pruebas

`main.blood` incluye pruebas para:

- Reconocer únicamente el error correcto del comando `/stop`.
- Eliminar colores sin alterar los nombres de los jugadores.
- Limitar y navegar por el historial de consola.
- Detectar entradas, salidas y pausa del servidor.

Ejecuta las pruebas con:

```bash
blood test
```

## Notas y limitaciones

- El enlace FFI está configurado actualmente para macOS.
- El servidor debe aceptar comandos mediante stdin.
- MCAdmin requiere una terminal interactiva.
- `server.jar` debe estar en el directorio de trabajo actual.
- La compatibilidad con Linux y Windows no está configurada en `package.blood`.
