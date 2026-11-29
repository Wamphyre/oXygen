# Informe de pruebas

oXygen 1.2.2 · VST3 Linux x86-64 · 29 de noviembre de 2026

## Alcance

El VST3 se compiló y se probó en un entorno Ubuntu 24.04 LTS con JUCE 8.0.9. El banco interno usa el ejecutable de pruebas de JUCE. Pedalboard 0.9.17 carga el bundle VST3 para verificar el comportamiento desde un anfitrión. Las pruebas del editor se ejecutaron en X11. **15 de 15 ejecuciones de suite aprobadas.**

| Prueba | Verificación |
| --- | --- |
| Suites automatizadas | Cinco suites repetidas tres veces. Abarcan catálogo, DSP, etapas opcionales y los dos asistentes. |
| Catálogo de módulos | Veinte módulos y 231 parámetros del rack. Se prueban 1.046 valores y gestos de automatización en ambos sentidos, así como su recuperación al volver a cargar el estado. |
| Procesamiento | 1.046 cambios individuales renderizados y 1.200 casos combinados de automatización, bypass y reset. Mono y estéreo desde 16 hasta 192 kHz. |
| Anfitrión VST3 | 232 controles, incluido el bypass global. Se comprueban los extremos de los controles, la restauración de estado y el audio de cada etapa activa con bloques de 64, 127 y 512 muestras a 48 kHz. |
| Editor y asistentes | Inserción, bypass y retirada de las etapas opcionales. Captura, importación, cancelación, vista previa y aplicación de propuestas. |

## Bypass a 48 kHz

Las tandas comprueban que el bypass de módulos y el bypass global dejan la misma salida seca alineada. Los offsets corresponden a las configuraciones probadas.

| Configuración | Latencia en muestras |
| --- | --- |
| Rack de fábrica | 301 |
| Rack de fábrica con Stem EQ | 2.349 |
| Rack de fábrica con Master Rebalance | 2.349 |
| Rack de fábrica con Exciter | 362 |
| Rack de fábrica con Unlimiter | 397 |

---

# Método y reproducibilidad

## Banco DSP

El barrido combinó parámetros a 16, 22,05, 44,1, 48, 96 y 192 kHz, en mono y estéreo, con tamaños de bloque variables. La comprobación del bypass incluye el retardo de la cadena, la reactivación tras el bypass y el reset. El banco de asistentes verifica la captura por muestras, la carga y cancelación de referencias, el rechazo de propuestas obsoletas y la concordancia entre la preescucha y el render aplicado.

## Estado VST3 y audio

La prueba desde Pedalboard recarga el estado en otra instancia y comprueba los valores. Activa cada uno de los veinte módulos por separado con un estímulo determinista. La salida debe ser finita y mostrar una diferencia medible frente a la señal seca con los ajustes del banco. La latencia de la ruta seca se verifica con impulsos. Los datos corresponden a la versión Linux x86-64 y a las combinaciones probadas.

## Repetir el banco

Configure el proyecto con las pruebas y construya el ejecutable y el bundle.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOXYGEN_BUILD_TESTS=ON
cmake --build build --target oXygen_VST3 oXygenDSPTests
ctest --test-dir build --output-on-failure --repeat until-fail:3
```

Exporte los estados del rack con `oXygenDSPTests --export-module-states /tmp/oxygen-states`. Ejecute `Tests/verify_vst3_catalogue.py` con el bundle y el directorio de estados. Seleccione 64, 127 o 512 con `--block`. La comprobación requiere Python, NumPy y Pedalboard. Ejecute las pruebas del editor con un servidor X11.

## Datos del paquete

El archivo `test-results.json` acompaña al paquete y registra las tandas, los resultados por módulo y el SHA-256 del binario que se probó.
