# Przygotowanie środowiska i kompilacja firmware

[English](BUILDING.md) · [O projekcie](../README.pl.md) · [Testy i CI](TESTING.pl.md)

Polecenia wykonuj z katalogu głównego Fiesty, chyba że rozdział wskazuje inaczej. Do podglądu
ECU wystarczy po przygotowaniu środowiska [uruchomić zadanie
viewera](../src/ECU/README.pl.md). Poniższe polecenia służą również do osobnego budowania,
wgrywania i debugowania.

## Środowiska programistyczne

- **Linux** jest podstawowym środowiskiem firmware, aplikacji desktopowej i kontroli jakości.
- **WSL2** korzysta z procedur linuksowych, ale wgrywanie wymaga dostępu do USB
  lub dysku BOOTSEL. Jeśli WSL go nie widzi, użyj powłoki po stronie Windows.
- **Windows** obsługuje rozwój firmware modułów z rejestru. Uruchom
  `src/JaszczurHAL/runmefirst.ps1`, a następnie zadania VS Code lub
  `src/JaszczurHAL/vscode/entry/jh-vscode.cmd`. Testy hostowe, cppcheck, MISRA,
  Valgrind i aplikacja desktopowa pozostają przeznaczone głównie dla Linuksa.
- **macOS** nie został sprawdzony. Nie ma potwierdzonej pełnej procedury
  przygotowania środowiska i pracy ze sprzętem.

## Przygotowanie Linuksa lub WSL

Pobierz projekt z submodułami według [wprowadzenia](../README.pl.md#pierwsze-kroki).
Na Linuksie zgodnym z Debianem lub Raspberry Pi OS użyj `runmefirst.sh` jako zwykły użytkownik.
Skrypt **przed przygotowaniem środowiska** usuwa katalogi `build_test` i `.build`
wszystkich modułów firmware oraz `build` SerialConfiguratora, także przy
pomijaniu kompilacji lub testów. Zachowuje katalogi kompilacji HAL, źródła
i lokalne ustawienia VS Code. W jednym checkoucie działa jeden przebieg:
drugie `runmefirst.sh` lub `bootstrap.sh` uruchomione w trakcie pierwszego
kończy się od razu błędem i niczego nie usuwa.

```bash
bash runmefirst.sh
```

Następnie:

1. Instaluje pakiety apt i sprawdza Python 3 oraz bibliotekę uruchomieniową C++ dla Arm.
2. Inicjalizuje commit HAL zapisany w Fieście; lokalne zmiany HAL zatrzymują ten krok.
3. Przygotowuje zależności HAL, Pico SDK, picotool, PMD i wybraną przez HAL wersję cppcheck z dodatkiem MISRA.
4. Uruchamia [kontrole hostowe](TESTING.pl.md).
5. Buduje każdy moduł firmware i tworzy sprawdzony `firmware.manifest.json` obok `firmware.uf2`.
6. Buduje i testuje SerialConfigurator oraz tworzy pakiet Debiana, jeśli nie wyłączono tego kroku.

Lista pakietów znajduje się w
[`ensure-system-dependencies.sh`](../src/ECU/scripts/ensure-system-dependencies.sh).
Obejmuje toolchainy C/C++ i Arm, CMake, Ninja, Python, Git, curl, certyfikaty CA,
Perl, libusb, pkg-config, GTK4, dpkg-dev, libshumate, Xvfb, xauth, locales, Valgrind, clang-format,
clang-tidy, clang-tools i Javę dla PMD. Testy przeglądarki pomiarów VP37
potrzebują dodatkowo Chrome albo Chromium. Jeśli w `PATH` nie ma żadnego
programu z listy `scripts/test-browsers.txt`, skrypt instaluje pakiet
`chromium`, dostępny w Debianie, Raspberry Pi OS i Linux Mint. Ubuntu nie ma
takiego pakietu, więc tam najpierw zainstaluj Google Chrome.
Setup buduje cppcheck w wersji wybranej przez HAL; wersje z dystrybucji mogą
dawać inne wyniki analizy.

Skrypt używa `sudo` do apt. Uruchomienie całości jako root jest odrzucane,
ponieważ pozostawia katalogi kompilacji należące do roota. `ALLOW_ROOT=1`
jawnie wyłącza to sprawdzenie. Pozostałe opcje środowiskowe:

| Opcja | Działanie |
|---|---|
| `SKIP_APT=1` | Pomija instalację pakietów systemowych. |
| `APT_NONINTERACTIVE=1` | Wymaga instalacji apt przez sudo bez pytania o hasło. |
| `SKIP_TESTS=1` | Pomija krok testów hostowych bootstrapu. |
| `SKIP_BUILD=1` | Pomija kompilację firmware. |
| `SKIP_DESKTOP=1` | Pomija osobny krok kompilacji i pakowania aplikacji desktopowej. |
| `SKIP_DESKTOP_PACKAGE=1` | Buduje aplikację desktopową bez pakietu Debiana. |

Opcje nie wyłączają początkowego czyszczenia. Kontrole hostowe same obejmują
SerialConfigurator; `SKIP_DESKTOP` nie filtruje ich listy. Uruchamianie bez
nadzoru opisuje [instrukcja systemd](../src/ECU/scripts/systemd/README.pl.md).

## Kompilacja modułu

Przykład jawnie wybiera ECU i jego domyślny montaż `rp2350-plus`;
`--assembly rp2040-plus` buduje to samo ECU dla RP2040-Plus:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode build --project src/ECU --assembly rp2350-plus
```

Opcjonalnie zbuduj wariant debug albo odśwież IntelliSense:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode build-debug --project src/ECU --assembly rp2350-plus
src/JaszczurHAL/vscode/entry/jh-vscode refresh-intellisense --project src/ECU --assembly rp2350-plus
```

Dla innego modułu wybierz montaż z jego `device_tree.json`. Ustawienia firmware
i tożsamość USB pochodzą z `.vscode/jaszczurhal.project.json`, a lokalny wybór
jest zapisywany w ignorowanym `.vscode/jaszczurhal.local.json`. Przy jednym
montażu narzędzie może wybrać go automatycznie. Wynik rozwiązywania konfiguracji
można odczytać bez kompilacji:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode config-dump --project src/ECU --assembly rp2350-plus --json
```

Pliki `firmware.elf` i `firmware.uf2` trafiają do
`src/<Module>/.build/<target>/<assembly>/`. ECU używa
`src/ECU/.build/rp2350-arm/rp2350-plus/` (`src/ECU/.build/rp2040/rp2040-plus/`
dla RP2040-Plus). Obraz stanowiskowy zbudujesz poleceniem:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode build --project src/ECU --assembly rp2350-plus --variant BENCH
```

Ten obraz trafia do podkatalogu `variants/BENCH/` w katalogu montażu.
Jego testy funkcjonalne opisuje [dokumentacja ECU](../src/ECU/guides/BENCH.pl.md#obraz-stanowiskowy-i-sprzęt).
Zmiana montażu lub wariantu zmienia ścieżkę plików wynikowych; przed wyborem
obrazu do wgrania sprawdź ją przez `config-dump`.

Domyślny build Fiesta_clock obsługuje DS3231 z nowej płytki. Układ ma
stały adres I²C 0x68 na magistrali RTC montażu. Dla starszej płytki
z PCF8563 wybierz wariant `PCF8563`, który definiuje `RTC_pcf8563` bez
edycji `src/Fiesta_clock/hal_project_config.h`.

```bash
src/JaszczurHAL/vscode/entry/jh-vscode build --project src/Fiesta_clock --variant PCF8563
```

Oba korzystają z tej samej synchronizacji UTC i lokalnego czasu na ekranie.
DS3231 nie ma timera odliczającego PCF8563; aplikacja odpytuje czas
niezależnie od niego.

## Wgrywanie i monitor portu

Te polecenia działają na podłączonym sprzęcie:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode upload --project src/ECU --assembly rp2350-plus
src/JaszczurHAL/vscode/entry/jh-vscode monitor --project src/ECU
```

Jeśli urządzenie jest już w BOOTSEL, zamiast `upload` użyj:

```bash
src/JaszczurHAL/vscode/entry/jh-vscode upload-uf2 --project src/ECU --assembly rp2350-plus
```

`upload` sprawdza tożsamość USB i żąda przejścia do BOOTSEL przez port CDC
działającego firmware'u. `upload-uf2` korzysta z istniejącego dysku BOOTSEL.
Domyślne ID USB pochodzą z opisu wybranego targetu w JaszczurHAL.
Manifesty modułów pozostawiają VID/PID tym metadanym, aby zmiana montażu
wybierała również właściwą tożsamość USB.
Monitor wybiera moduł według tożsamości USB,
w Linuksie również przez
stałe ścieżki `/dev/serial/by-id/usb-Jaszczur_Fiesta_*`. Odpowiadają im zadania
VS Code `Project: Upload`, `Project: Upload (UF2 / BOOTSEL)` i
`Project: Serial Monitor`. Wzorcowe skróty to Ctrl+Shift+1 dla kompilacji, Ctrl+Shift+2 dla wgrywania
oraz Ctrl+Shift+3 dla monitora; skopiuj definicje modułu do ustawień skrótów użytkownika.

## Manifest dla konfiguratora

Zwykłe `jh-vscode build` tworzy pliki firmware. Bootstrap Fiesty dodatkowo
generuje i sprawdza manifest dla SerialConfiguratora. Po bezpośredniej kompilacji
przygotuj go jawnie dla wybranego UF2; ponów ten krok po każdej zmianie obrazu.
Przykład dla domyślnego obrazu ECU:

```bash
(
    set -e
    source src/common/scripts/fiesta-firmware-common.sh
    fiesta_prepare_manifest_for_uf2 "$PWD/src/ECU" \
        "$PWD/src/ECU/.build/rp2350-arm/rp2350-plus/firmware.uf2"
)
```

Helper zapisuje `firmware.manifest.json` obok UF2 i sprawdza moduł, nazwę pliku
oraz SHA-256 tym samym czytnikiem co SerialConfigurator. Odczytuje wersję
i identyfikator buildu z `config.h` modułu. Gdy nie są zdefiniowane jako
literały, używa wartości domyślnych. Przygotowanie manifestu wymaga CMake
3.22 lub nowszego, kompilatorów C/C++ dla hosta i zarządzanych zależności HAL.
[Protokół](../src/common/scDefinitions/PROTOCOL.pl.md#wgrywanie-firmware)
opisuje wymagane pola i opcjonalny, nieweryfikowany podpis. Przygotowanie
manifestu jest osobnym krokiem względem kompilacji i sprawdzania tożsamości USB.

## Debugowanie przez SWD

Podłącz sondę Raspberry Pi Debug Probe z CMSIS-DAP: `SC` do `SWCLK`, `SD` do
`SWDIO` oraz wspólną masę. Zapewnij zasilanie zgodnie z wymaganiami płytki.
Zainstaluj Cortex-Debug (`marus25.cortex-debug`) i udostępnij mu `openocd`
oraz `arm-none-eabi-gdb`. Setup HAL dla Windows ustawia ścieżki narzędzi
w profilu użytkownika VS Code; na innych systemach użyj PATH lub ustawień Cortex-Debug.

Otwórz katalog modułu, naciśnij F5 i wybierz profil montażu. ECU udostępnia
`Project: Debug rp2350-plus (RP2350 ARM)`, `Project: Debug rp2040-plus (RP2040)`
i ich odpowiedniki `variant: BENCH`. Każdy buduje wersję debug, wgrywa ją
i zatrzymuje wykonanie w `main`. Pozostałe moduły mają profile dla własnych
montaży RP2040. Generowane pliki obecnie nie zawierają profili samego
dołączenia do działającego układu.
Wgrywanie przez USB obsługuje `jh-vscode`; sonda służy do pracy Cortex-Debug/GDB.

## Generowane pliki konfiguracji

Wpis `kind: "inactive"` rezerwuje tylko indeks i nazwę w SerialConfiguratorze.
DPF zajmuje indeks 2; ECU, Clocks i RTC_Clock zachowują indeksy 0, 1 i 3.
Nieaktywna pozycja nie ma tokenu, identyfikacji USB, projektu firmware,
testów ani buildu CI. Jej zapisane ścieżki obrazów są ignorowane i pomijane
przy zapisie konfiguracji.

[`modules.json`](../modules.json) zawiera rodzaje modułów, tokeny, testy hostowe
i wybór modułów CI. `fiesta-modules` generuje nagłówek tokenów,
tabelę SerialConfiguratora i listy dla skryptów powłoki. Generator VS Code
czyta ten rejestr, rejestry HAL i montaże. Zachowuje własne taski
użytkownika i usuwa wygenerowane, których już nie tworzy, np. taski usuniętego wariantu.
Sprawdź oba z katalogu głównego:

```bash
"$(cmake -P scripts/fiesta_tool.cmake)" --repo-root . --check
cmake -P scripts/sync_vscode_projects.cmake -- --check
```

Synchronizator używa `jh ide vscode`. Aby sprawdzić inną kopię HAL, dodaj
`--jaszczurhal-root ŚCIEŻKA` po `--`. Starsze submoduły, które udostępniają
tylko generatory w Pythonie, nadal wymagają Pythona 3 do synchronizacji
VS Code i uruchamiania CPD.

Przed bezpośrednim konfigurowaniem buildu hostowego przez CMake przygotuj narzędzie HAL poleceniem `src/JaszczurHAL/scripts/jh --version` (Windows: `src/JaszczurHAL/scripts/jh.ps1 --version`). CMake sprawdza przygotowany program i generuje nim wczesny nagłówek sprzętu.

CMake buduje `tools/modules` w `.build/tools/modules` przez
`scripts/fiesta_tool.cmake`. Wymaga CMake 3.22, kompilatora C11/C++17 dla hosta
i źródeł jhbase z przypiętego HAL. `--check` nie zmienia generowanych plików;
regeneracja zapisuje LF, pozostawiając aktualne pliki bez zmian. Osobny build
i uruchomienie natywnych testów rejestru:

```bash
cmake -DFIESTA_TOOL_TESTS=ON -P scripts/fiesta_tool.cmake
```

Wynik `--json` ma `schemaVersion: 1`, sprawdzone definicje modułów, fragmenty
nazw USB i tekst generowanych plików. `--extra-sources MODUŁ` zwraca listę
źródeł; dodatkowe `--manifest PLIK` zwraca manifest z poprawionym
`JH_EXTRA_SOURCES`, bez zmiany pliku wejściowego.

Uruchomienie generatora bez `--check` odtwarza jego pliki wynikowe. Lokalny
hook pre-commit najpierw normalizuje pliki dodane do indeksu i dodaje je
ponownie. Na końcu uruchamia generator VS Code z `--stage`. Ten odtwarza pliki
w drzewie roboczym z jego zawartości, potem generuje je ponownie ze źródeł
dodanych do indeksu i dodaje te, które się różnią. Commit zawiera więc
pliki VS Code zgodne ze źródłami, które zatwierdza. Niedodane zmiany, na
przykład w `modules.json`, zostają poza nim. `scripts/configure_git_hooks.cmake`
konfiguruje ścieżkę hooka w Linuksie, macOS i Windows. Zmiany generatora utrzymuj razem z wymaganą przez
nie wersją HAL; zobacz [aktualizację zależności](../DEPENDENCIES.pl.md).

SerialConfigurator ma osobną [instrukcję kompilacji](../src/SerialConfigurator/README.pl.md#kompilacja).
