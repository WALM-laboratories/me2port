# Диагностический запуск ME2 под Linux

`me2-runner` запускает сгенерированный гостевой код и отправляет события в SDL-окно `me2-loading-start`. Загрузочный ролик работает независимо от гостевого процесса. Сборка использует D3D9 без вывода изображения: даже если появится событие `D3D9`, оно не означает показ игрового кадра.

## Сборка

В отдельной папке подготовьте `me2/`, `crt/`, `cpp/`, `pxl/`, `pxc/`, `pxcook/`, `nxcook/`, `pxext/`, `pxcuda/`, `umbra/` и `physxdevice/`, каждый с результатами рекомпиляции и `image.bin`. Префиксы должны совпадать с именами папок. Входной PE32-файл для `physxdevice` уже есть в `game/Binaries/PhysXDevice.dll`. Подставьте пути к уже сгенерированным артефактам или используйте:

```bash
mkdir -p build/startup/images
python3 source/recomp/recomp.py game/Binaries/MassEffect2.exe build/startup/images/me2 --prefix me2
python3 source/recomp/recomp.py game/msvcr80.dll build/startup/images/crt --prefix crt
python3 source/recomp/recomp.py game/msvcp80.dll build/startup/images/cpp --prefix cpp
python3 tools/physx/prepare.py --game game --images build/startup/images
python3 tools/physx/prepare.py --cooking build/physx/9.09.0814/selected/2.8.0/NxCooking.dll \
    --images build/startup/images
python3 source/recomp/recomp.py game/Binaries/NxCooking.dll build/startup/images/nxcook \
    --prefix nxcook --base 12800000
python3 source/recomp/recomp.py game/Binaries/PhysXExtensions.dll build/startup/images/pxext \
    --prefix pxext --base 12a00000
cabextract -F 'physxcudart_20.dll.8411CAB1_77D8_41F8_B107_07F845725F8D' \
    -d build/physx/9.09.0814/cudart build/physx/9.09.0814/PhysX_9.09.0814_SystemSoftware.exe
python3 tools/physx/prepare.py \
    --cudart build/physx/9.09.0814/cudart/physxcudart_20.dll.8411CAB1_77D8_41F8_B107_07F845725F8D \
    --images build/startup/images
python3 tools/prepare_umbra.py --dll game/Binaries/umbra.dll --images build/startup/images
python3 source/recomp/recomp.py game/Binaries/PhysXDevice.dll build/startup/images/physxdevice \
    --prefix physxdevice --base 13700000
make -C source/startup -j3
make -C source/loading startup WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include
```

Команда `prepare.py` проверяет точные SHA-256 `PhysXLoader.dll` и `PhysXCore.dll` из пакета NVIDIA 9.09.0814. Источник `pxcook` — отдельный файл из этого же пакета, кабинетный член `NxCooking.dll.7ED65BD8_8C4A_4040_9194_D559408A0820` с SHA-256 `f5471468a767659e3e46de3c87b4de24cb7d04f04e1216e7952bad556bc1108d`. MSI устанавливает его под именем `v2.8.0\PhysXCooking.dll`. Не используйте вместо него `game/Binaries/NxCooking.dll`: это другая сборка.

`make -C source/startup IMAGES=/absolute/path` принимает альтернативную папку. `GENOPT=-O0` (по умолчанию) ускоряет диагностическую сборку; для сборки с другими флагами используйте отдельный каталог через `make BUILD=/absolute/path ...`.

`--cudart` проверяет SHA-256 `e7b1965ab2ba441c2f4040f6203c10e7d9f02bfbb794a25d2a022d95b6f01c70` перед генерацией `pxcuda`. Windows-установщик не запускается; системная установка CUDA не нужна для этого диагностического запуска.

## Запуск с окном

```bash
mkdir -p build/startup/state
build/loading/me2-loading-start /path/to/clip/loading.wpk /path/to/clip/loading.wav \
    source/style/korataki.otf --runner "$PWD/build/startup/me2-runner" \
    --game "$PWD/game" --images "$PWD/build/startup/images" --docs "$PWD/build/startup/state"
```

Папка `--docs` должна существовать и быть доступной для записи. Каждый запуск создаёт отдельный `me2-runner.*.log`; путь выводится в терминал. Закрытие окна завершает только принадлежащий ему процесс. `--verify-only` у `me2-runner` проверяет образы на соответствие собранным модулям, не выполняя `DllMain` или точку входа. Для ручного запуска достаточно направить событийный FD в файл: `... --events-fd 3 3>events.tsv`.

В первом проверенном запуске ME2 остановилась на `SHELL32.dll!CommandLineToArgvW`. После реализации этой функции игра создала гостевой поток, но упёрлась в заглушку `FindResourceW(NULL, 1010, RT_RCDATA)`. Ресурс есть в `MassEffect2.exe` (язык 1033, 1 байт); код `317` возник уже при форматировании ошибки. Теперь рантайм читает ресурсы с числовыми идентификаторами через `FindResourceW`, `LoadResource`, `SizeofResource` и `LockResource`.

Десятисекундный прогон после исправления закончился раньше инициализации. GDB показал рабочий поток в `WaitForSingleObject`, тогда как главный обрабатывал строки конфигурации и переходил к другим функциям (REA `ev_7c5c2a0259bbe10bbfa29bb6907e2341cd4e55dce21db5aae8cde181598e440d`, `ev_fe84de4f19b52d1764fae5f2ebd1d0d2c3c2683e8fae7293ef13fc0f96f97b56`). В прогоне с лимитом 60 секунд первый фатальный вызов зафиксирован примерно на 17-й секунде: отсутствует `POWRPROF.dll!CallNtPowerInformation`, уровень `11`, буфер `0xc0` байт. `Direct3DCreate9` до ошибки не наблюдался. Логи прогона: `/tmp/opencode/me2-long-start.CJqQfV4Q/`.

После добавления `ProcessorInformation` (Linux CPU affinity и частоты `cpufreq`; до 32 гостевых процессоров, как у `GetSystemInfo`) игра прочитала в том числе русский TLK и достигла `Direct3DCreate9(32)`. Нулевой бэкенд не вывел кадров. Следующая фатальная ошибка примерно через 24 секунды от запуска — `d3dx9_39.dll!D3DXCheckVersion`, аргументы `32` и `39`. Логи: `/tmp/opencode/me2-power-proof.BlQqvCcX/`.

Раннер передаёт гостю `-CompatScale=2`, штатный параметр ME2 для выбора уровня `AppCompat` вместо автооценки железа. Данные о CPU и возможности D3D9 не подменяются. В прогоне с этим параметром предупреждения не было; D3D9 по-прежнему создавался, а запуск остановился на `D3DXCheckVersion`. Логи: `/tmp/opencode/me2-compat-proof.rZQLBJd9/`.

Рантайм теперь принимает пару версий D3D9/D3DX `(32, 39)` в `D3DXCheckVersion`. Это только проверка версии, не реализация компилятора шейдеров. В контрольном прогоне ME2 прошла эту проверку, запустила ещё один поток и попыталась загрузить `PhysXLoader.dll`. Загрузчик вернул `0`, игра сообщила об ошибке инициализации физики и завершилась через `ExitProcess(1)`. В локальных `game/` и `reference/` `PhysXLoader.dll` не найден; `game/24980_install.vdf` ссылается на `PhysX_9.09.0814_SystemSoftware.exe`. Логи: `/tmp/opencode/me2-d3dx-proof.vFtbxTzU/`.

После подключения официального пакета ELF проверяет шесть образов. ME2 дошла до D3D9; `PhysXLoader.dll` и `v2.8.0\PhysXCooking.dll` загрузились по запросам игры, оба `DllMain` вернули `1`. `PhysXCore.dll` отображён в гостевую память, но его реальная инициализация и ненулевой возврат `NxCreatePhysicsSDK` ещё не наблюдались. Новый первый фатальный вызов — `PhysXExtensions.dll!NxCreateExtension`. Логи: `/tmp/opencode/me2-physx-cooking.cYrzYy6B/`.

После подключения игровых `NxCooking.dll` и `PhysXExtensions.dll` прошли проверку восемь образов. `PhysXExtensions.dll` разрешила реальный `NxPlatformMismatch` из игрового `NxCooking.dll`, обе библиотеки прошли `DllMain`. ME2 миновала прежний блокер, после чего Loader запросил `v2.8.0\PhysXCore.dll`. Инициализация ядра остановилась на `physxcudart_20.dll!__cudaRegisterFatBinary`, до возврата SDK. Регистрация встроенного CUDA-кода при загрузке библиотеки сама по себе не доказывает, что выбран GPU-режим физики. Логи: `/tmp/opencode/me2-physx-extensions.MoSQbmSF/`.

### Текущий рубеж PhysX 2.8.0

После подключения оригинальной `physxcudart_20.dll` раннер проверил все девять образов. В реальном запуске ME2 `NxCreatePhysicsSDK` вернул ненулевой гостевой указатель (`01c80780` в контрольном прогоне). Следующий фатальный вызов — отсутствующий импорт `umbra.dll!??0Services@LibraryDefs@Umbra@@QAE@XZ`. Логи: `/tmp/opencode/me2-cpu-cuda.NsS1vW6B/`.

В отдельном прогоне до той же ошибки GDB зафиксировал 18 вызовов `__cudaRegisterFatBinary` и ни одного входа в `cudaConfigureCall` или `cudaLaunch` (REA `ev_52d145f7edee2d670bf0f3506c0d1a197af54777fc3a6731bbe4784c0e08f29e`). Это наблюдение об инициализации, а не доказательство выбора CPU-режима или выполнения шага симуляции. Проверенной границы шага в игре или отдельной сцене пока нет. CPU-профиля нет, кандидат для Vulkan не выбран.

### Инициализация Umbra и D3DX

Штатная игровая DLL верифицируется по SHA-256 перед рекомпиляцией. GDB подтвердил, что все 48 слотов импорта ME2 для Umbra указывают на её сгенерированные экспорты. Первый прогон остановился в `DllMain` Umbra на `pushfw` по гостевому адресу `0x12ea72ec` до события `ENTRY`. Логи: `/tmp/opencode/me2-umbra.q7GYNJoo/`.

После добавления `pushfw` / `popfw` рекомпилятор сгенерировал Umbra без неподдерживаемых инструкций среди обнаруженного кода. `--verify-only` проверил 10/10 образов. В реальном запуске `DllMain` Umbra вернул `1`, ME2 достигла `ENTRY` и `D3D9`, а `NxCreatePhysicsSDK` снова вернул ненулевой указатель. Следующий фатальный вызов — `d3dx10_39.dll!D3DXMatrixInverse`. Завершённый шаг CPU-симуляции в этом прогоне не подтверждён. Логи: `/tmp/opencode/me2-flags.Lf41yzJw/`.

Импорт `d3dx10_39.dll!D3DXMatrixInverse` теперь использует существующую реализацию обращения матрицы из D3DX9. Это только математическая функция, не поддержка D3DX10 или вывод изображения. GDB подтвердил, что ME2 вызвала эту реализацию. Без отладчика раннер не завершился за 90 секунд; последняя запись — предупреждение SEH: для адреса `0x0093df06` нет активного кадра функции `0x0093d790`. Причинная связь предупреждения с тайм-аутом ещё не установлена. Завершённый шаг PhysX на CPU не наблюдался. Логи: `/tmp/opencode/me2-inverse.ENMXDQjr/`.

## Проверка без игры

```bash
make -C source/startup check-runner
make -C source/loading check-startup WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include
```

С готовыми образами `make -C source/startup check-physxdevice WEBP_ARCHIVE=/path/to/libwebp.a WEBP_CFLAGS=-I/path/to/include` проверяет отложенную инициализацию PhysXDevice и вызовы из PhysXCore без запуска ME2.

### Диагностическое окно X11

Для прямого запуска добавьте `--window` к аргументам `me2-runner`. Для сборки нужны `pkg-config`, SDL2, X11, Wayland и заголовки со статическим архивом libwebp (`libsdl2-dev`, `libx11-dev`, `libwayland-dev`, `libwebp-dev` в Debian/Ubuntu). Без флага раннер работает без окна. На Wayland или X11 можно [запустить заставку и игру в одном окне](../loading/README.md#запуск-порта-в-одном-окне). Игровой ввод пока не подключён. `FIRST_PRESENT` означает успешный вывод в настоящее окно, а не его создание.
