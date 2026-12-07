# CONSOLE LINK PAPIELGUAPO

**Versión 1.7.1 · Windows x64 · VST3 · C++17 / JUCE 8**

Consola virtual con **64 firmas de canal**, control por grupos VCA, HEAT y microvariaciones ANALOG independientes entre L y R. Diseñada para mezclar dentro del DAW con diferencias sutiles entre canales y sin un generador de ruido añadido.

[Descargar VST3](https://github.com/papielguapo/console-link-papielguapo/releases/latest) · [VCA Comp](https://github.com/papielguapo/vca-comp-papielguapo) · [Inflator](https://github.com/papielguapo/inflator-papielguapo)

![Console Link: VCA y Channel, captura real con ANALOG activado](docs/console-link-vca-channel.png)

## Cómo usarlo

1. Inserta una instancia en cada pista y selecciona **Channel**. Elige un CHANNEL ID entre 01 y 64, o usa RND.
2. Selecciona un grupo para vincular los canales. Inserta otra instancia en modo **VCA** y elige ese grupo para controlar los parámetros compartidos.
3. Ajusta TOLERANCE para las diferencias estáticas de respuesta y TRIM para el nivel. Activa HEAT para su tratamiento armónico; Drive y Tone se controlan desde VCA y se procesan en los canales.
4. Activa **ANALOG** si quieres microvariaciones lentas de respuesta, con diferencias L/R. Viene apagado de fábrica. Un Channel puede excluirse del control ANALOG del grupo.

El VCA controla el grupo; no suma una segunda etapa de saturación de master. También se puede utilizar un Channel de forma local sin grupo.

## Tolerance, HEAT y ANALOG

| Control | Función |
| --- | --- |
| TOLERANCE | Firma fija por ID: microganancia y dos shelves RC de fase mínima, alrededor de 120 Hz y 6.5 kHz. |
| HEAT | Tratamiento armónico con Drive y Tone. Su medidor conserva la lectura del centro a los laterales en amarillo/naranja. |
| ANALOG | Deriva suave de coeficientes con tiempos independientes para ganancia, graves y agudos; aporta pequeñas diferencias variables entre L y R. |
| L/R LINK | Vincula las tolerancias fijas. ANALOG mantiene su deriva L/R independiente. |
| Stereo Difference | Ajuste de separación de ANALOG en el menú contextual; 0 % produce una deriva L/R coherente. |

ANALOG no añade hiss, hum ni una señal de ruido al audio. Tampoco añade una etapa de oversampling ni latencia propia. La señal se vuelve ligeramente variable en el tiempo: puede producir bandas laterales de modulación, aunque el silencio inicial permanece en cero en las pruebas. No es un ensanchador M/S fijo ni una emulación medida de una SSL, Neve o BAE concreta.

Los cambios están acotados: microganancia aproximada de ±0.005 dB y peso de shelves de hasta aproximadamente ±0.04 dB. Los destinos cambian lentamente y se suavizan; no se fuerza el movimiento de una gráfica como objetivo sonoro.

## Interfaz

HEAT o CHANNEL arriba; TOLERANCE y TRIM debajo. Knobs del mismo tamaño, botones cuadrados **HEAT · ANALOG · IN**, medidor OUT segmentado con escala de azul a rojo, RMS/correlación y estereoscopio de diamante. El selector Quality queda debajo de los botones en VCA; Channel muestra su estado nativo.

La ventana nueva se abre a **300 × 531 píxeles**, se puede redimensionar y recuerda el tamaño elegido. Las capturas muestran los editores reales con ANALOG encendido; ese botón está apagado por defecto.

## Compatibilidad

Se mantienen los identificadores VST3 y parámetros existentes; los nuevos parámetros ANALOG se añaden al final. Las sesiones antiguas abren ANALOG apagado. Las firmas originales 01–32 se conservan con ANALOG OFF; se añaden las 33–64. Al ampliarse el rango de CHANNEL ID, conviene revisar automatizaciones antiguas que controlen su valor normalizado.

El modo nativo de Channel y VCA con Quality Off tiene cero muestras de latencia. El modo Quality activo de VCA puede comunicar 553 muestras; esa latencia pertenece al resampling, no a ANALOG.

## Verificación

Pruebas DSP y ANALOG superadas: 64 firmas únicas, estados antiguos/nuevos, silencio, separación L/R, independencia del tamaño de bloque, cuatro frecuencias de muestreo, grupos/exclusiones, bypass y transiciones suaves. La matriz de 384 firmas antiguas conserva el hash `e7cc27ec5c52d9dd8822888d1ef28aac9d35e5709e94eaeaf2e6a9aa6895bd62`.

La [medición local de CPU](docs/analog-cpu.csv) se hizo a 48 kHz, estéreo, bloques de 256 y HEAT apagado: 64 instancias pasan de aproximadamente 11.81 % a 17.40 % de un núcleo equivalente al activar ANALOG. Son mediciones serializadas sin GUI, no el porcentaje total que mostrará cualquier DAW.

Consulta [la validación previa](docs/VALIDATION-1.6.md) y [la procedencia del código](PROVENANCE.md). Este proyecto independiente no está afiliado ni avalado por fabricantes de hardware o plugins comerciales.

## Instalar

Descarga el ZIP de Releases y copia la carpeta completa `CONSOLE LINK.vst3` a `C:/Program Files/Common Files/VST3/`. Cierra el DAW antes de sustituir la versión instalada y vuelve a escanear los plugins si es necesario.

## Compilar

```powershell
cmake -S . -B build -A x64 -DCONSOLE_LINK_BUILD_TESTS=ON
cmake --build build --config Release --target ConsoleLink_VST3 ConsoleLinkTests --parallel 4
ctest --test-dir build -C Release --output-on-failure
```

El bundle se genera en `build/ConsoleLink_artefacts/Release/VST3/`. Las pruebas de `Tests/` permiten verificar el comportamiento nativo sin cargar plugins comerciales.
