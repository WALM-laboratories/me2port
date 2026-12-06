# Загрузочное окно ME2 — Linux-стенд

Стенд открывает окно сразу и показывает видео, звук и белый статус Korataki 25 px при 1280×720 без прогресс-бара. Загрузчик **имитируется**: это проверка экрана, не запуск Mass Effect 2.

## Подготовка видео

В любом редакторе экспортируйте из `source/style/loading.mp4` последовательность кадров с постоянной частотой 24 fps и звук в WAV: 48 кГц, стерео, PCM S16LE. Сохраните отдельные кадры WebP под именами `000000.webp`, `000001.webp` и далее. Если редактор выдаёт PNG, можно использовать офлайн-конвертер, например `cwebp`. На каждый видеокадр нужно ровно 2000 аудиосэмплов на канал; укоротите или дополните дорожку до этой длины перед упаковкой.

```bash
python3 tools/loading/pack.py --frames /path/to/frames --wav /path/to/clip.wav \
    --fps 24 --output /path/to/new-clip-dir
```

Пакет `loading.wpk` и файл `loading.wav` по умолчанию читаются потоково. Не копируйте исходный MP4 или генерируемые ассеты в каталог сборки. [Формат пакета](FORMAT.md).

## Сборка и запуск

Зависимости сборки: SDL2 2.0.18+, компилятор C11, заголовки и статический архив `libwebp`. Если архив не в стандартном поисковом пути, передайте `WEBP_ARCHIVE` и `WEBP_CFLAGS` явно. На машине игрока нужны SDL2 и обычные системные библиотеки; FFmpeg, SDL_ttf и динамическая `libwebp` не нужны.

```bash
make -C source/loading WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include
build/loading/me2-loading-demo /path/to/clip/loading.wpk /path/to/clip/loading.wav \
    source/style/korataki.otf --stress --demo-exit-ms 7000
```

Уберите `--stress` для прогона без искусственной нагрузки. `--no-audio` проверяет монотонные видеочасы; `--demo-error` имитирует остановку запуска. В конце демонстрационного запуска окно показывает статус «первый кадр (демо)» — игрового изображения в стенде нет. Закрытие окна останавливает воспроизведение. Ошибка пакета оставляет видимый статус без видео и пишет причину в stderr.

## Что проверять

```bash
make -C source/loading check WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include
readelf -d build/loading/me2-loading-demo
```

Автотесты используют SDL dummy и не подтверждают слышимость звука. В оконном прогоне аудиопровалы — число буферов, куда пришлось добавить тишину из-за недостачи PCM. Метрики SDL не являются замером звука на физическом выходе. `max_event_gap_ms` считается на всём протяжении цикла, включая открытие аудиоустройства, а не только во время имитированной блокировки.

## Запуск порта в одном окне

Полный локальный пакет `build/loading/full/` содержит 8 651 кадр (6:00 при 24 кадрах/с) и синхронную дорожку PCM WAV. Запустите из корня проекта:

```bash
mkdir -p build/startup/state
ME1_RENDERER=vulkan ME1_SPV_LIB="$PWD/build/startup/table-provenance/libme1spv.so" \
    ./build/startup/me2-runner --window --game "$PWD/game" \
    --images "$PWD/build/startup/images" --docs "$PWD/build/startup/state" \
    --loading-wpk build/loading/full/loading.wpk --loading-wav build/loading/full/loading.wav \
    --loading-font source/style/korataki.otf
```

Заставка и игра используют одно и то же нативное окно. `Direct3DCreate9` только меняет статус; переход запрашивает игровой презентер при поступлении первого кадра. `FIRST_PRESENT` означает успешную подачу кадра в окно. Для GLES вместо двух переменных Vulkan можно указать `ME1_GL=1`. Сборка раннера также использует заголовки и статический архив libwebp (`WEBP_CFLAGS` и `WEBP_ARCHIVE`, если они вне стандартных путей). Отдельный `me2-loading-start` остаётся стендом протокола дочернего процесса.

Для внутриигровых роликов Bink используйте `build/startup/me2-runner-media-compat` вместо `me2-runner`, с теми же аргументами. В стандартном раннере `BinkOpen` остаётся заглушкой. Для первой подготовки этой сборки из корня проекта:

```bash
python3 -B tools/startup/prepare_compat_dlls.py --game game --images build/startup/images
make -C source/startup media-compat
```

Подготовка не перезаписывает готовые образы `binkw32`, `nvtt` и `cudart`; если они уже есть, пропустите первый шаг. Проверенный звуковой путь Bink использует DirectSound; Miles не поддерживается.
