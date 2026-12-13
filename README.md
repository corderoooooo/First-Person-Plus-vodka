# First Person Plus (VODKA)

Mejora la **primera persona de VODKA** (F7) con **ViceHook** (versión de Xbox Series 1.0.2.1 del juego):

- **FOV fijo** (120° por defecto): al apuntar no hace zoom.
- **Movimiento estilo bodycam**: balanceo de pasos, inercia al girar con inclinación, respiración, temblor de mano, golpe al aterrizar y retroceso al disparar. Se suaviza al apuntar.
- **Viñeta de lente** en los bordes.

No usa una cámara de script: modifica el propio frame de la cámara del juego en el mismo punto que usa VODKA para su FOV de primera persona, encadenándose delante de su gancho. Por eso no añade retraso, la rueda de armas funciona y la puntería del juego no cambia (el movimiento solo afecta a lo que se ve).

## Requisitos

- El juego en su versión **Xbox Series 1.0.2.1** con **VODKA** (probado con 0.7.0).
- **ViceHook** en la carpeta `mods` de VODKA.

## Instalación

1. Descarga la última versión desde [Releases](../../releases) o la carpeta `release`.
2. Copia en la carpeta `mods` de VODKA (junto a `ViceHook.dll`):
   - `FirstPersonPlus.asi`
   - `FirstPersonPlus.ini`
   - la carpeta `FirstPersonPlus` (con `vignette.png`)
3. Abre el juego y activa la primera persona de VODKA con **F7**.

**J** activa o desactiva el mod. No recargues los plugins de ViceHook con el juego abierto: este mod modifica código del juego en marcha; cierra y abre el juego para aplicar cambios.

## Configuración (`FirstPersonPlus.ini`)

| Opción | Qué hace |
|---|---|
| `fov` | FOV en primera persona (grados horizontales a 16:9). `0` = dejar el de VODKA y el zoom del juego |
| `sway` | Balanceo de pasos y respiración |
| `shake` | Temblor de mano |
| `lag` | Inercia e inclinación al girar |
| `recoil` | Retroceso al disparar |
| `vineta` | Intensidad de la viñeta (0 a 1) |

Los multiplicadores van de 0 (apagado) a 2 (el doble).

## Compilar

Con MinGW-w64:

```bash
x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static -s -o FirstPersonPlus.asi src/FirstPersonPlus.cpp
```

O ejecuta `build.sh` / `build.bat`.

## Créditos

- Offsets y comprobaciones de la cámara: VODKA 0.7.0, `apps/larp/src/first_person_fov.rs` (skuza y colaboradores, GPL-3.0-or-later).
- ViceHook por su API de plugins y su base de datos de natives.

## Licencia

GPL-3.0-or-later, como VODKA, del que proceden los offsets. Ver [LICENSE](LICENSE).
