# Testy hostowe i CI

[English](TESTING.md) · [Przygotowanie środowiska](BUILDING.pl.md) · [MISRA](../MISRA.pl.md)

Testy hostowe uruchamiają kod z mockami HAL, bez podłączonej płytki. Sprawdzają logikę
programu; pomiary elektryczne, mechanika i czasy sprzętowe wymagają osobnej walidacji.

## Kontrole lokalne

Po [przygotowaniu narzędzi](BUILDING.pl.md#przygotowanie-linuksa-lub-wsl)
uruchom z katalogu głównego:

```bash
./runalltests.sh -j8
```

Runner sprawdza dostępność narzędzi, buduje projekty hostowe, uruchamia CTest
z `-LE static-analysis`, a następnie cppcheck dla modułów, które go wybrały,
bramkę MISRA, PMD CPD, Valgrind i clang-tidy. Analiza statyczna działa osobno,
żeby jej czas nie wyglądał jak zawieszony test wykonania. Logi trafiają do
`/tmp/fiesta_*`.

Każdy moduł z testami hostowymi jest budowany i testowany dwa razy: w Debug
oraz w Release, tak jak w CI, w `<katalog buildu>/release` (np.
`src/SerialConfigurator/build/release`). Release sprawdza też optymalizację
i włączone przez kompilator mechanizmy ochrony libc. Etapy Valgrinda
i clang-tidy sprawdzają oba buildy każdego modułu.

Bramka i CI ECU sprawdzają pod Valgrindem również natywny rejestr modułów.
Osobno uruchomisz tę kontrolę poleceniem
`cmake -DFIESTA_TOOL_MEMCHECK=ON -P scripts/fiesta_tool.cmake`.

Testy GUI korzystają z bieżącego ekranu albo Xvfb przez
`scripts/sc-with-display.sh`. Brak ekranu i Xvfb jest błędem. Widok pomiarów
Clocks jest sprawdzany w bieżącym locale oraz jawnie w `C` i każdym locale
z `scripts/test-locales.txt`; skrypt przygotowania środowiska generuje je
i sprawdza, czy działają. Na Debianie i Raspberry Pi OS `locale-gen` buduje
tylko wpisy włączone w `/etc/locale.gen`, więc skrypt najpierw je tam włącza.
Ten sam runner otacza target Valgrinda SC, więc Valgrind sprawdza sam plik
binarny testu. Suppressje obejmują opisane stosy systemowych bibliotek GTK,
Mesa EGL, Pango i fontconfig oraz loader glibc podczas startu GTK; błędy
aplikacji nadal przerywają kontrolę.
Uruchomione bezpośrednio bez ekranu testy paska postępu i karty Tests są
w CTest oznaczone jako pominięte.

Po błędzie `check-valgrind` wypisuje te raporty `MemoryChecker.*.log`
z bieżącego przebiegu, w których Valgrind znalazł błąd, proces zginął od
sygnału albo raport się urwał, razem ze stosami alokacji. Raporty testów bez
takiego problemu zostają w `Testing/Temporary`. Na końcu wyjścia stoi
podsumowanie nieudanych testów: przy każdym widać, czy Valgrind znalazł
błędy, oraz linie błędów z wyjścia testu, np. nieudaną asercję Unity. Daily
bootstrap wysyła mailem tylko koniec logu, więc to podsumowanie wystarcza, żeby
zobaczyć, co padło. Job CI SerialConfiguratora zapisuje też
katalog `Testing/` jako artefakt `serial-configurator-test-reports`, również
po nieudanym teście.

`--skip-cppcheck`, `--skip-valgrind` i `--skip-clang-tidy` pozwalają pomijać
wybrane kontrole podczas pracy. Taki przebieg nie potwierdza przejścia pełnej
bramki. `-j<N>` określa równoległość kompilacji.

Bramka MISRA odrzuca aktywne znaleziska w zakresie współdzielonego VP37
i Adjustometera po uwzględnieniu udokumentowanych wyciszeń. Pozostała część
ECU ma raport analizy. Zobacz [zakres i zasady odstępstw](../MISRA.pl.md).

PMD CPD używa wersji wybranej przez HAL i progów 100 tokenów dla C/C++ oraz
50 dla Pythona. Kod produkcyjny jest porównywany wewnątrz modułu lub narzędzia, a testy
hostowe i Python w całym repozytorium. Każda grupa duplikatów zatrzymuje
bramkę. Współdzielone helpery testów należą do [`src/common/tests/`](../src/common/tests/).

## Testy pojedynczego modułu

Przykład ECU, wykonywany z katalogu głównego. Przygotuj `jh`, zanim CMake
rozwiąże konfigurację sprzętu montażu:

```bash
src/JaszczurHAL/scripts/jh --version
cmake -S src/ECU -B src/ECU/build_test -DCMAKE_BUILD_TYPE=Release
cmake --build src/ECU/build_test --parallel
ctest --test-dir src/ECU/build_test --output-on-failure -LE static-analysis
```

Dla Clocks, Adjustometera lub VP37TestBench wybierz katalog
odpowiedniego modułu. Aplikację desktopową opisuje
[instrukcja SerialConfiguratora](../src/SerialConfigurator/README.pl.md#testy).
Listę zarejestrowanych testów pokaże `ctest --test-dir src/ECU/build_test -N`.
Samo wylistowanie nie uruchamia testów.

Testy ECU można też budować natywnie w MSVC. Po zainstalowaniu Visual Studio
Build Tools i CMake uruchom w PowerShell:

```powershell
& src/JaszczurHAL/scripts/jh.ps1 --version
cmake -S src/ECU -B .build/ecu-x64 -G "Visual Studio 18 2026" -A x64 -DECU_ENABLE_CPPCHECK_TARGET=OFF
cmake --build .build/ecu-x64 --config Debug --parallel
ctest --test-dir .build/ecu-x64 -C Debug --output-on-failure -LE static-analysis
```

Powtórz dla `Release`, a następnie z `-A Win32` w osobnym katalogu builda.
MSVC używa `/W4 /WX /permissive-` dla bibliotek ECU i wspólnych modułów;
kod C++ korzysta z C++17. Wrapper cppcheck wymaga powłoki Unix, dlatego
ten natywny build wyłącza jego target. Analizę statyczną i pozostałe moduły
hostowe sprawdza pełna bramka na Linuksie.

Testy narzędzi uruchomisz przez `cmake -P tests/check_tooling.cmake`. Poniższe
polecenia uruchamiają tylko testy wyświetlacza i czasu Fiesta_clock.

```bash
cmake -S tests -B .build/tooling-tests -DCMAKE_BUILD_TYPE=Release
cmake --build .build/tooling-tests --parallel 4
ctest --test-dir .build/tooling-tests --output-on-failure -R '^clock_'
```

## Sprawdzenie aktualizacji HAL

Aby sprawdzić inny HAL, przygotuj odrębną kopię Fiesty z wybraną wersją
w `src/JaszczurHAL`. Testy sprawdzają, czy `FIESTA_HAL_ROOT` oraz
`jaszczurhal.root` w modułach wskazują ten sam katalog.

Postępuj według [DEPENDENCIES.pl.md](../DEPENDENCIES.pl.md). Oprócz bramki
hostowej zbuduj release i debug **każdego modułu firmware** z `modules.json`,
w tym VP37TestBench, oraz sprawdź zadeklarowane warianty, takie jak ECU BENCH.
[Instrukcja kompilacji](BUILDING.pl.md#generowane-pliki-konfiguracji) podaje
kontrole rejestru i plików VS Code. Wybór modułów CI jest węższy od tej
lokalnej walidacji firmware.

## Co obejmują modele

Rejestr [`modules.json`](../modules.json) wyznacza listy lokalnych buildów
firmware i testów hostowych. Moduły firmware z polem `hostTests` używają mocka
HAL i testów kompilowanych jako C++; SerialConfigurator ma własny projekt
w C. Fiesta_clock ma buildy firmware oraz test wyświetlacza uruchamiany
przez CTest. Kompiluje on kod ekranów, renderer HAL
i sterownik SSD1306 z symulowaną obsługą wejść/wyjść. Model pamięci
kontrolera interpretuje adresowanie i zapis danych I²C, a obrazy znaków
w obu rozmiarach są porównywane z zapisami ze starego sterownika. Testy
obejmują też komendy usypiania i budzenia. Drugi test kompiluje kod obsługi
czasu i CAN zegara ze sterownikiem RTC z HAL, modelem rejestrów PCF8563,
modelem DS18B20 i symulowanymi wywołaniami CAN, flasha oraz konfiguratora.
Sprawdza znacznik UTC, przeliczanie CET/CEST, ustawianie RTC według UTC
z GPS, ramki `0x130` i `0x132` oraz zmianę czasu przyciskami
i konfiguratorem. Testy wymagają kompilatora C/C++
na hoście, bez podłączonej płytki. Nie potwierdzają zgodności fizycznego
panelu ani nie mierzą czasu działania na sprzęcie. VP37TestBench uczestniczy w lokalnej kompilacji i testach,
ale `ci: false` wyłącza go z macierzy firmware CI.

Hostowy build ECU obejmuje także [przeglądarkę pomiarów VP37](../tools/vp37-viewer/README.pl.md).
Jej testy parsera i stron czytają niezależne fixture'y i działają w CTest
oraz Valgrindzie razem z testami ECU. Narzędzie można też budować osobno.

## Zakres CI

| Workflow | Kontrole |
|---|---|
| [ecu-tests.yml](../.github/workflows/ecu-tests.yml) | Kompilacja ECU, testy, cppcheck, Valgrind i clang-tidy; testy CTest z katalogu głównego, także po zmianach w modułach, które czytają. |
| [clocks-tests.yml](../.github/workflows/clocks-tests.yml), [adjustometer-tests.yml](../.github/workflows/adjustometer-tests.yml) | Kompilacja modułu, testy, Valgrind i clang-tidy. |
| [serial-configurator-tests.yml](../.github/workflows/serial-configurator-tests.yml) | Kompilacja GUI/CLI, testy, Valgrind i clang-tidy. |
| [firmware-build-scripts.yml](../.github/workflows/firmware-build-scripts.yml) | Release/debug modułów firmware wybranych do CI. |
| [windows-firmware.yml](../.github/workflows/windows-firmware.yml) | Kontrola generowania, buildy firmware i bazy komend kompilacji w Windows dla tego samego wyboru modułów. |
| [ecu-cppcheck.yml](../.github/workflows/ecu-cppcheck.yml) | Ręczne porównanie cppcheck z bazą ECU. |
| [ecu-misra.yml](../.github/workflows/ecu-misra.yml) | Ręczne wygenerowanie raportów MISRA. |

Joby Linux działają na `ubuntu-24.04`. Przypięty obraz utrzymuje te same
wersje systemowych GTK, Mesa i Valgrinda między przebiegami; przejście na
nowsze wydanie Ubuntu wymaga zmiany `runs-on`.

Filtry ścieżek w workflow wybierają przebiegi po zmianach modułu, kodu
współdzielonego, narzędzi lub wskaźnika HAL.
[`tests/test_module_registry.cmake`](../tests/test_module_registry.cmake) porównuje
listy modułów z rejestrem. Wgrywanie na urządzenie wymaga ręcznego sprawdzenia;
udana kompilacja nie potwierdza zachowania sprzętu.

[Codzienny runner systemd](../src/ECU/scripts/systemd/README.pl.md) przygotowuje
środowisko, testuje i buduje projekt w Linuksie, a wynik wysyła e-mailem.
Resetuje checkout do wybranej gałęzi zdalnej; nie używaj do tej usługi katalogu
z lokalnymi zmianami programistycznymi.
