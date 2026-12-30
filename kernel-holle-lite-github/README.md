# Kernel HÖLLE Lite

![Signature](https://img.shields.io/badge/signature-Aggregat%204%20-%20Chile-0b7285)
![License](https://img.shields.io/badge/license-Apache--2.0-blue)
![RAM Budget](https://img.shields.io/badge/RAM-8%20MiB%20hard%20budget-2b8a3e)
![Real Usage](https://img.shields.io/badge/real%20usage-1.63%20MiB-2b8a3e)
![Release](https://img.shields.io/badge/release-v1.0.0-6f42c1)

**Firma:** Aggregat 4 - Chile  
**Licencia:** Apache-2.0  
**Arquitectura:** microkernel x86-32 Multiboot, bare-metal, un solo núcleo  
**Presupuesto duro de RAM:** 8 MiB (8,388,608 bytes)  
**Uso real verificado:** 1,710,280 bytes = **1.63 MiB** (20% del presupuesto)

Kernel HÖLLE Lite es una implementación portable y endurecida del **Esquema
Maestro de Kernel HÖLLE** en **Othila 64**, con runtime freestanding en C y
assembler x86 de 32 bits. Cuatro dominios Othila (`K0`–`K3`) se compilan a
imágenes Hölle ISA `.himg`, se embeben en la imagen de arranque y se ejecutan
sobre un puente compacto **holle-vm** con memoria bicameral, IDT real de 256
entradas, bus compartido sin bloqueos, bóveda transaccional de engramas,
motor entero optimizado con degradación Q-HAL clásica, multiplexación temporal
cooperativa y consola de ingeniería `holle>`.

El kernel arranca desde un ELF Multiboot directo, una ISO El Torito o una
imagen USB cruda, y solo termina QEMU después de superar todas las pruebas de
dominio, contención de fallos, comandos de consola, higiene de memoria e
integridad.

---

## Arquitectura K0..K3

| Dominio | Rol | Fuente | Responsabilidades |
|---|---|---|---|
| **K0 Somatic** | Descubrimiento y orquestación | `src/k0_somatic.oth` | Arranque, `RO_TOPOLOGY` con `BIOS_BRICK_MASK`, membrana bicameral, despacho de K1/K2/K3 |
| **K1 Administrative** | Administración y almacenamiento | `src/k1_admin.oth` | Bóveda de engramas, lecturas controladas `.himg`, colas y anillos SPSC del bus |
| **K2 Cognitive** | Cómputo tensorial | `src/k2_cognitive.oth` | `VDOT_I8`, matmul `I4` + ReLU/RMSNorm, matmul ternario `T2`, Q-HAL `NullQpuTransport` |
| **K3 Sensorial** | Sensado, contención y apagado | `src/k3_sensorial.oth` | Frontera `INTENT_IN`/`ACTION_OUT`, auditoría CRC32, recuperación de época, homeostasis y wipe |

Cada dominio corre sobre su propia pila física de 32 KiB dentro de su arena
privada. La ejecución incluye cambio real de pila (`holle_switch_stack_call`)
y registra eventos NoC con etiquetas de clase `0x0A`–`0x0E`.

---

## Presupuesto duro de 8 MiB y memoria bicameral

El mapa lógico ocupa exactamente **8 MiB** dentro de
`[0x00100000, 0x00900000)`:

| Región | Rango físico | Tamaño | Política |
|---|---|---:|---|
| Arena privada K0 | `0x00100000`–`0x0027FFFF` | 1.50 MiB | Exclusiva K0 |
| Arena privada K1 | `0x00280000`–`0x003FFFFF` | 1.50 MiB | Exclusiva K1 |
| Arena privada K2 | `0x00400000`–`0x0057FFFF` | 1.50 MiB | Exclusiva K2 |
| Arena privada K3 | `0x00580000`–`0x006FFFFF` | 1.50 MiB | Exclusiva K3 |
| Cámara Externa | `0x00700000`–`0x008FFFFF` | 2.00 MiB | Compartida entre dominios |

### Propiedades de la memoria bicameral

- **Arenas privadas:** cada dominio dispone de 1.50 MiB; las páginas de
  demanda del VM se asignan estrictamente dentro de su arena y se validan con
  `holle_mem_arena_contains()`.
- **Pilas aisladas:** 32 KiB al inicio de cada arena, con canarios verificados
  en `hwinfo` y cambio real de pila al entrar/salir de cada dominio.
- **Cámara Externa:** 2 MiB compartidos con portal de control fijo:

| Objeto | Dirección | Uso |
|---|---|---|
| `HolleSharedBus` | `0x00700000` | Bus SPSC sin bloqueos, épocas y registro de fallos |
| `EngramVault` | `0x00704000` | Slots transaccionales A/B de 4096 bytes |
| `INTENT_IN` | `0x00708000` | Buzón de intención de 64 bytes |
| `ACTION_OUT` | `0x00708100` | Buzón de acción de 64 bytes |

- **Paginación x86 real:** mapa identidad de 16 MiB con tablas de 4 KiB.
- **Protección de código y datos:** `.text` y `.rodata` se marcan de solo
  lectura a nivel de PTE y se activa `CR0.WP=1`, por lo que incluso las
  escrituras de anillo 0 a esas páginas generan `#PF`.
- **Límite físico:** bajo QEMU `-m 8M` el firmware reporta fin utilizable en
  `0x007E0000`; todos los portales y arenas quedan respaldados físicamente y
  las operaciones de limpieza se recortan a ese límite.

### Uso real verificado

```text
K3: memory homeostasis used=1710280 bytes
    (kernel+pool=1048576B+stacks=128KiB+chamber_ctrl=32KiB+boot_stack=64KiB)
    = 1.63/8.00 MB (20% of budget)
    bicameral=4x1.50MiB+2.00MiB
    status=OK

[hwinfo] ram_used=1710280 bytes <= 8.00 MB=yes pool_pages=16 epoch=1
```

---

## HolleSharedBus

`kernel/holle_bus.h` y `kernel/holle_bus.c` implementan el núcleo de
comunicación sin bloqueos alojado en `0x00700000`, alineado a 64 bytes.

- **Magic:** `0x484F4C4C455F4255` (`"HOLLE_BU"`), versión 2.
- **Anillos:** 6 anillos SPSC de 8 slots (capacidad efectiva 7) con `head` y
  `tail` en líneas de caché separadas para evitar *false sharing*.
- **Publicación:** cargas/almacenes atómicos con semántica `ACQUIRE`/`RELEASE`
  y barreras de compilador; sin spinlocks.
- **Paquete:** `HollePacket64` de 64 bytes exactos, empaquetado y alineado a
  64 bytes, con CRC32 IEEE sobre los bytes `0..59`.
- **Carga útil:** payload opaco de 36 bytes o **ráfaga HISA inline** con hasta
  cuatro palabras ISA de 64 bits.
- **Fallos y épocas:** `FaultRecord faults[16]` de 32 bytes cada uno y
  `domain_epochs[4]` con actualización atómica.

| Anillo | Enlace |
|---|---|
| 0 | K0 → K1 |
| 1 | K1 → K2 |
| 2 | K2 → K3 |
| 3 | K3 → K0 |
| 4 | K0 → K3 (frontera e intentos) |
| 5 | K3 → K1 (frontera y acciones) |

---

## Bóveda de engramas

`kernel/engram_vault.h` y `kernel/engram_vault.c` implementan una bóveda
transaccional de páginas de **4096 bytes exactos**, con `_Static_assert` de
tamaño y doble búfer Slot A / Slot B.

| Campo de `EngramPage` | Tamaño | Descripción |
|---|---:|---|
| `signature[20]` | 20 B | Primeros 20 bytes de `KERNEL_HOLLE_ENGRAME_` |
| `vector[32]` | 32 B | Vector prototipo INT8 de 32 elementos |
| `hash64` | 8 B | FNV-1a 64-bit sobre el payload de 4032 B |
| `crc32q` | 4 B | CRC-32Q con polinomio `0x814141AB`, init 0, sin reflexión |
| `payload[4032]` | 4032 B | Datos deterministas sellados |

Total: `20 + 32 + 8 + 4 + 4032 = 4096` bytes.

- Cada escritura llena el slot inactivo, calcula hash y CRC32Q, verifica la
  página completa y solo entonces conmuta `active_slot`.
- Una escritura rasgada o corrupta se rechaza y no reemplaza el slot
  comprometido.
- La búsqueda asociativa evalúa `cognitive_dot_product_int8()` sobre ambos
  slots válidos y devuelve el de mayor puntuación.

---

## Frontera bicameral `INTENT_IN / ACTION_OUT`

K3 expone una frontera estable para futuras capas superiores del sistema:

- **`INTENT_IN`** (`0x00708000`, 64 bytes): magic `INTE`, tipo de intención,
  flags, época, payload de 44 bytes y CRC32 sobre 60 bytes. Se transfiere por
  el anillo SPSC 4 (`K0 → K3`).
- **`ACTION_OUT`** (`0x00708100`, 64 bytes): magic `ACTN`, tipo de intención,
  acción `ACCEPT`, estado `0`, época, detalle de 40 bytes y CRC32 sobre 60
  bytes. Se transfiere por el anillo SPSC 5 (`K3 → K1`).

Ambos buzones tienen `_Static_assert` de 64 bytes y validación de CRC antes de
aceptar la acción.

---

## Otros subsistemas endurecidos

- **IDT real y `fault_box`:** 256 compuertas, stubs para los 32 vectores de
  excepción, IRQ0 del PIT y vectores `#UD` (6), `#GP` (13) y `#PF` (14). Las
  excepciones se registran en `FaultRecord`, incrementan la época del dominio
  y se recuperan reescribiendo el EIP del marco sin desenrollar la pila ni
  tumbar K0.
- **Motor entero y Q-HAL:** GEMM 64×64×64 con cuatro acumuladores
  independientes, RMSNorm entera en Q16, matmul `I4` fusionado con ReLU y
  matmul ternario `T2`. `NullQpuTransport` rechaza determinísticamente todo
  offload; `L_BRANCH_LIQUID` (`0x27`) mide con `RDTSC` y degrada a la rama
  clásica basada en la bandera cero.
- **Multiplexor temporal cooperativo:** PIC remapeado, PIT a 100 Hz,
  detección de APIC por CPUID, slices por dominio, secciones críticas mínimas
  con `cli`/restauración de banderas y ausencia de spinlocks o esperas activas.
- **Consola `holle>`:** parser de línea con siete comandos de diagnóstico
  ejecutados automáticamente al arranque:
  `hwinfo`, `bus`, `engram_test`, `hisa_run`, `failover_test`,
  `fault_inject` y `wipe`.
- **Apagado amnésico:** cuatro pasadas verificadas (`0xFF`, `0x00`, `0xA5`,
  `0x00`) sobre toda la arena físicamente utilizable, con verificación de
  ceros y reseteo del estado del VM y Q-HAL.

---

## Release v1.0.0

Los artefactos finales verificados están en `releases/`:

| Archivo | Descripción |
|---|---|
| `releases/holle-kernel-lite.elf` | Kernel Multiboot x86-32 listo para arranque directo |
| `releases/holle-kernel-lite.iso` | Imagen ISO El Torito con GRUB BIOS |
| `releases/holle-kernel-lite-usb.img` | Imagen USB cruda con MBR, GRUB y ext2 |
| `releases/SHA256SUMS.txt` | Hashes SHA-256 verificables de los tres artefactos |

Verificación de integridad:

```sh
cd releases
sha256sum -c SHA256SUMS.txt
```

---

## Compilación y pruebas

Requisitos: toolchain **Hipatia** (`hipatia-64`, `hipatia-asm`) en `PATH`,
GCC/ld/binutils de 32 bits, `qemu-system-i386`, `grub-mkimage`, `mkisofs`,
`mke2fs` y Python 3. El `Makefile` descubre las herramientas por entorno o
`PATH`; se pueden sobrescribir con variables como `HIPATIA64`, `HIPATIA_ASM` o
`QEMU`.

| Comando | Propósito |
|---|---|
| `make all` | Compila K0..K3, ensambla `.himg`, enlaza el ELF y genera ISO + imagen USB |
| `make test` | Ejecuta `check`, `trace`, `run`, `run-iso` y `run-usb` con QEMU `-m 8M -smp 1` |
| `make run` | Arranca el ELF Multiboot directo y valida los 7 comandos de consola |
| `make run-iso` | Arranca la ISO El Torito y valida el autotest completo |
| `make run-usb` | Arranca la imagen USB cruda como disco IDE y valida el autotest completo |
| `make check` | Ejecuta `hipatia-64 check` sobre K0..K3 y el test Othila |
| `make trace` | Ejecuta `hipatia-64 run --trace` sobre los cinco módulos Othila |
| `make clean` | Elimina `build/` |

Las pruebas QEMU usan:

```sh
qemu-system-i386 -m 8M -smp 1 -display none -no-reboot \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04
```

El éxito se reconoce por código de salida **33** y la línea:

```text
HOLLE-LITE: ALL AUTOTESTS PASS
```

### Evidencia de verificación de la release

- `make clean && make all && make test`: **código 0**, sin errores ni
  advertencias de C/linker.
- `hipatia-64 check`: **0 errores** en K0, K1, K2, K3 y el test Othila.
- `hipatia-64 run --trace`: los cinco módulos terminan con `run OK:` y
  `trap=none`.
- Las tres rutas de arranque (ELF, ISO y USB) reportan:
  `[shell] autotest commands=7/7 status=PASS` y
  `HOLLE-LITE: ALL AUTOTESTS PASS`.
- `[hwinfo]`: `wp=1 paging=1 cr3=0x00078000 text_ro=yes rodata_ro=yes
  ro_pte_ok=1 guard=yes`.
- `[failover]`: `K1 epoch=1 K2 epoch=3 K0=alive recoveries=4 status=PASS`.
- `[engram_test]`: `active_slot=0 tx_seq=3 dotA=4857 dotB=8151
  search_slot=1 crc_ok=A:1,B:1 status=PASS`.
- `[wipe]`: `verified_zero=yes amnesiac=ON`, `status=PASS`.
- RAM contabilizada: **1,710,280 bytes = 1.63/8.00 MiB (20%)**.

---

## ABI interno resumido

Los detalles completos están en `vm/holle_abi.h`, `README` de ingeniería y
cabeceras de subsistema.

### Selectores `hw::telem_read(sel)`

| Selector | Servicio |
|---|---|
| `0x01` | Descubrimiento BIOS (`BIOS_BRICK_MASK`) |
| `0x02` | Verificación de membrana bicameral |
| `0x0F` | Armado de anomalía CRC32 |
| `0x10` | Auditoría CRC32 de propriocepción |
| `0x11` | Estado de auditoría (`0x77` si hay anomalía) |
| `0x12` | Recuperación y avance de época |
| `0x13` | Homeostasis de memoria |
| `0x14` | Armado del wipe seguro |
| `0x20`–`0x23` | Lecturas controladas de bloques `.himg` |
| `0x30` | Inicialización de anillos del bus |
| `0x31` | Encolado de `HollePacket64` |
| `0x32` | Drenaje y validación de paquetes |
| `0x40` | Frontera K3 `INTENT_IN` |
| `0x41` | Frontera K3 `ACTION_OUT` |
| `0x42` | Auditoría `fault_box`/IDT/bus |
| `0x44` | Autoprueba de bóveda de engramas |
| `0x45` | Degradación Q-HAL clásica |

### Estructuras verificadas en compilación

- `sizeof(HollePacket64) == 64`
- `sizeof(HolleIntentIn) == 64`
- `sizeof(HolleActionOut) == 64`
- `sizeof(FaultRecord) == 32`
- `sizeof(EngramPage) == 4096`

---

## Documentación y enlaces

- **Monografía en Zenodo:** <https://doi.org/10.5281/zenodo.25776843>
- **Othila 64 en GitHub:** <https://github.com/aggregat-4-cl/othila-64>
- **Portal Othila 64:** <https://aggregat-4-cl.github.io/othila-64/>
- **Repositorio de esta release:** <https://github.com/aggregat-4-cl/kernel-holle-lite>

---

## Alcance y exclusiones

Esta release implementa el microkernel HÖLLE Lite para un núcleo x86-32 con
presupuesto de 8 MiB y sin QPU física. Deliberadamente **no** incluye:

- SMP multicore, PCID, NVMe ni VT-x/EPT.
- Capa AIOS superior.
- Drivers de disco del host posteriores al arranque.

El perfil portátil usa PIT de 100 Hz, Q-HAL con `NullQpuTransport` y
degradación clásica determinista.

---

## Firma y licencia

- **Firma:** Aggregat 4 - Chile
- **Licencia:** Apache-2.0 (`LICENSE`)
- **Aviso:** `NOTICE`

Todos los archivos de código, scripts, configuración y documentación llevan la
firma **Aggregat 4 - Chile** y la licencia **Apache-2.0**, sin rastros
personales, rutas privadas, direcciones IP ni usuarios locales.
