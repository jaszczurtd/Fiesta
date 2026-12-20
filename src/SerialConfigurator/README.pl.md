# SerialConfigurator

[English](README.md) · [O Fieście](../../README.pl.md) · [Protokół](../common/scDefinitions/PROTOCOL.pl.md)

SerialConfigurator to aplikacja C/GTK4 dla Linuksa do wykrywania modułów USB,
odczytu i zmiany ustawień, wgrywania firmware i testów stanowiskowych ECU.
CLI używa tej samej biblioteki do wykrywania, ustawień, GPS, testów
oraz uwierzytelnionego wejścia do bootloadera. Pełna aktualizacja firmware
odbywa się w GUI.

## Kompilacja

Pracuj w `src/SerialConfigurator`. W Linuksie zgodnym z Debianem zainstaluj:

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config libgtk-4-dev dpkg-dev python3
```

`libshumate-dev` włącza mapę OpenStreetMap; bez niego karta mapy wyświetla
informację zastępczą. `valgrind`, `clang-tidy` i `clang-tools` umożliwiają
lokalne kontrole jakości. Instaluje je również [setup Fiesty](../../doc/BUILDING.pl.md).

Po inicjalizacji submodułu JaszczurHAL przygotuj wymaganą przez niego wersję
jhbase przed konfiguracją SerialConfiguratora. Jeśli używasz osobnego checkoutu
HAL, uruchom z niego skrypt `scripts/ensure_jhbase.sh` i wskaż ten sam katalog
przez `SC_JASZCZURHAL_DIR`.

```bash
bash ../JaszczurHAL/scripts/ensure_jhbase.sh
cmake -S . -B build
cmake --build build
./build/serial-configurator
```

CMake używa `SC_JASZCZURHAL_DIR=../JaszczurHAL`, czyli submodułu Fiesty.
Osobny checkout wskaż przez `-DSC_JASZCZURHAL_DIR=/absolute/path/to/JaszczurHAL`.
Build wymaga kodeka ramek i źródeł kryptografii/uwierzytelniania HAL;
ich brak zatrzymuje konfigurację. Kompiluje `hal_serial_frame.h`,
`hal_crypto.cpp` i `hal_sc_auth.cpp` bez lokalnych kopii implementacji.
Dwa ostatnie zapewniają Base64, MD5, SHA-256/HMAC-SHA256, ChaCha20-Poly1305
i to samo uwierzytelnianie przez UID co firmware, przez `sc_crypto.h` i `sc_auth.h`.

## Wykrywanie i wybór modułu

Kliknij **Wykryj moduły Fiesta**. Skan w tle wysyła `HELLO` do urządzeń
`/dev/serial/by-id/usb-Jaszczur_Fiesta_*`, odczytuje metadane i katalogi
parametrów oraz sprawdza każdy `SC_GET_PARAM` względem zakresu i wartości
domyślnej. Okno pokazuje `Wykrywanie...`. Poprawna odpowiedź zmienia wskaźnik
modułu na zielony; log pokazuje szczegóły. Skan sprawdza wszystkich kandydatów,
aby zgłosić niejednoznaczny wybór przy powtórzonych modułach.
Dwuklik na wykrytym module otwiera jego stronę na karcie Wartości.

W aktywnej sesji konfiguratora moduł wycisza log debugowania, a sesja nie ma
limitu czasu. **Rozłącz** wysyła `SC_BYE` do wykrytych modułów, usuwa wykryty
stan i ustawia wskaźniki na czerwono. Zamknięcie okna, a także Ctrl-C i SIGTERM,
kończy sesje tak samo; podczas wykrywania lub wgrywania okno zamyka się po ich
zakończeniu. CLI wysyła `SC_BYE` po każdym poleceniu.

Rejestr wybiera do protokołu ECU, Clocks i RTC_Clock.
Adjustometer i VP37TestBench nie są obsługiwane przez konfigurator.
Odczyt nie wymaga uwierzytelnienia:

```bash
./build/serial-configurator-cli detect
./build/serial-configurator-cli list
./build/serial-configurator-cli meta --module ECU
./build/serial-configurator-cli param-list --module ECU
./build/serial-configurator-cli get-values --uid E661A4D1234567AB
./build/serial-configurator-cli get-param nominal_rpm --module ECU
```

UID w przykładzie zastąp odczytanym z własnej płytki. Wybierz urządzenie
przez `--module`, `--uid` lub `--port`. Niejednoznaczny wybór jest odrzucany.
Odpowiedzi parametrów pokazują rozpoznane typy `BOOL`, `INT`, `UINT`, `FLOAT` lub `TEXT`.

## Zmiana ustawień

ECU udostępnia zapisywane progi w wersjonowanym bloku KV. RTC_Clock przyjmuje
`rtc_year/month/day/hour/minute/second` w czasie CET/CEST i zapisuje je w RTC
jako UTC. Pole `rtc_integrity` tylko do odczytu ma wartość 1 wyłącznie wtedy,
gdy RTC zawiera zaufany czas UTC. Commit sprawdza pełną datę, w tym lata
przestępne. Clocks
pokazuje progi tylko do odczytu, bez utrwalania.

Na karcie Wartości edytuj pola ECU, wybierz **Użyj**, a potem **Zapisz**,
aby sprawdzić i zastosować zmiany. **Cofnij** przywraca kopię roboczą
z aktywnych wartości. Zapis wymaga uwierzytelnienia. CLI obsługuje te same kroki:

```bash
./build/serial-configurator-cli set-param --id nominal_rpm --value 900 --module ECU
./build/serial-configurator-cli commit-params --module ECU
./build/serial-configurator-cli revert-params --module ECU
```

Pojedynczą zmianę w jednej uwierzytelnionej sesji wykonasz tak:

```bash
./build/serial-configurator-cli set-and-commit --id nominal_rpm --value 900 --module ECU
```

Po błędzie commita `set-and-commit` próbuje wycofać kopię roboczą.
[Opis protokołu](../common/scDefinitions/PROTOCOL.pl.md#parametry) wyjaśnia
schematy zapisu i rozszerzanie katalogu bez utraty zapisanych wartości.

### Data i godzina RTC_Clock

Strona RTC_Clock pokazuje kalendarz z datą i trzy pola czasu CET/CEST.
Strefa czasowa komputera nie zmienia wpisanych wartości. Kalendarz pozwala
wybrać tylko lata zgłaszane przez moduł, w obecnym firmware 2000-2099.
Wiersz nad formularzem informuje, czy zegar ma zaufany czas.

**Ustaw datę i godzinę** wysyła wszystkie sześć wartości, także gdy zmieniła
się tylko minuta, a potem wykonuje commit. Pierwszy błąd przerywa zapis,
a strona prosi moduł o wycofanie kopii roboczej. Wiersz stanu pod formularzem
pokazuje, co się nie powiodło, także nieudane wycofanie. Po udanym zapisie
strona ponownie odczytuje zegar. **Odczytaj z urządzenia** pokazuje czas,
który zegar ma w tej chwili, i nie wymaga uwierzytelnienia. Ustawianie jest
niedostępne do pierwszego udanego odczytu.

## Wgrywanie firmware

Przygotuj UF2 i jego [manifest](../../doc/BUILDING.pl.md#manifest-dla-konfiguratora).
Sekcja każdego modułu w GUI pozwala wybrać obraz i opcjonalny manifest,
zapamiętuje ścieżki w `flash-paths.json` i pokazuje postęp. Okno wyboru
zaczyna od zapamiętanego katalogu, potem próbuje katalogu drugiego pola
wyboru, a następnie `./<Module>/.build`, jeśli jest dostępny.

Manifest wymaga `module_name`, `fw_version`, `build_id` i `sha256`.
Opcjonalne `uf2_file` pozwala odnaleźć obraz obok manifestu przy wyborze
samego manifestu; musi zawierać nazwę bez ścieżki. `signature` jest
odczytywane, ale nie weryfikowane: obsługa ed25519 nie została wdrożona.

Aktualizacja wykonuje kolejno:

1. Sprawdza format UF2, manifest, tożsamość modułu i SHA-256.
2. Uwierzytelnia sesję przez `HELLO`, `SC_AUTH_BEGIN` i `SC_AUTH_PROVE`, używając HMAC-SHA256 i klucza z UID. Wyzwanie jest jednorazowe; nowe `HELLO` usuwa uwierzytelnienie.
3. Wysyła `SC_REBOOT_BOOTLOADER` i czeka na potwierdzenie.
4. Wyszukuje dysk BOOTSEL w `/media/$USER` lub `/run/media/$USER` (`RPI-RP2*` albo `RP2350`).
5. Kopiuje UF2 porcjami, po czym czeka na ten sam UID w `/dev/serial/by-id/`.
6. Ponawia `HELLO` i, jeśli operacja tego wymaga, porównuje wersję firmware z manifestem.

Pasek postępu pulsuje podczas oczekiwania i pokazuje ułamek przy kopiowaniu.
W trakcie aktualizacji wykrywanie, przyciski Flash innych modułów i pola
wyboru plików są nieaktywne. `ScFlashStatus` rozróżnia błędy, np.
`MANIFEST_MODULE_MISMATCH`, `BOOTSEL_TIMEOUT` i `POST_FLASH_FW_MISMATCH`.

CLI może uwierzytelnić sesję i zażądać wejścia do bootloadera:

```bash
./build/serial-configurator-cli reboot-bootloader --module ECU \
  --manifest /path/to/firmware.manifest.json
```

To polecenie nie wykonuje kopiowania UF2 i ponownego połączenia z sekwencji GUI.

## Odczyty Clocks i mapa

Otwarta zakładka wartości Clocks odświeża wskazania co sekundę. Prędkość ABS jest podana
w km/h, ciśnienie oleju w barach, a oba kanały EGT w °C. Brakujący lub
nieaktualny pomiar jest oznaczony `--`; błąd transmisji również czyści
wskazania. Podczas wykrywania i wgrywania wskazania gasną, a odpytywanie
jest wstrzymane. Ukryte zakładki nie odpytują modułu. Format liczb zależy od locale.
Parametry Clocks są tylko do odczytu. Mapa korzysta z GPS Clocks i usuwa
stary znacznik po utracie fixa, modułu lub USB; odpytywanie wraca po wykryciu.

DPF jest widoczny jako nieaktywny. Nie można go wykryć, wybrać do wgrywania
ani przypisać mu ścieżki firmware'u. Stare ścieżki wycofanego modułu są odrzucane.


## Odczyt GPS

```bash
./build/serial-configurator-cli get-gps --module Clocks
```

Clocks raportuje dostępność, szerokość i długość geograficzną, prędkość oraz
czas UTC przez `SC_GET_GPS`. Karta GPS View odpytuje co 4 s. Z libshumate
pokazuje znacznik OpenStreetMap i centrowanie; bez niego informację zastępczą.

## Testy funkcjonalne

Strony ECU i Clocks na karcie Values zawierają Settings i Tests. ECU
udostępnia testy stanowiskowe nastawnika VP37. Clocks ma pięć testów
fabrycznych zegarów: kontrolki ładowania, kontrolki ciśnienia oleju,
obrotomierza, prędkościomierza i buzzera.

`SC_TEST_LIST` dostarcza testy z opisami, parametrami, Defaults i Run.
Parametr wspólny dla wszystkich testów, np. czas kroku w Clocks, ma jedno
pole nad kartami testów. **Run sequence** uruchamia testy należące do
sekwencji; **Skip** i **Stop** działają na bieżący test. Firmware bez testów
lub poleceń pokazuje **No tests available**.

Run uwierzytelnia sesję, wysyła edytowane parametry i uruchamia test.
Parametry obowiązują do resetu modułu. Panel statusu pokazuje test,
inicjatora, krok sekwencji, czas, postęp i ostatni wynik. Dla ECU pokazuje
też zadane i zmierzone położenie nastawnika, a gdy ECU ich nie podaje,
informuje o tym.
Odpytuje co 250 ms podczas swojego testu, również gdy użytkownik ogląda inną
kartę. Moduł zatrzymuje test po końcu sesji albo po 3 s bez poleceń
testowych. Zamknięcie okna, rozłączenie lub nowe wykrywanie kończy więc test;
wyjście Clocks wraca wtedy do pomiaru.

Testy funkcjonalne ECU wymagają obrazu `BENCH`, w którym blokada RPM
konfiguratora jest domyślnie wyłączona (`ECU_SC_TESTS_RPM_INTERLOCK=0`).
Build ECU z opcją ustawioną na `1` odrzuca lub zatrzymuje testy konfiguratora
powyżej `ECU_SC_TESTS_RPM_LIMIT` rpm. Testy Clocks są w każdym obrazie Clocks
i nie mają blokady.

```bash
./build/serial-configurator-cli test-list --module ECU
./build/serial-configurator-cli test-set --id cyclic_passes --value 2 --module ECU
./build/serial-configurator-cli test-run all --module ECU
./build/serial-configurator-cli test-status --module ECU
./build/serial-configurator-cli test-skip --module ECU
./build/serial-configurator-cli test-stop --module ECU
./build/serial-configurator-cli test-set --id step_ms --value 3000 --module Clocks
./build/serial-configurator-cli test-run rpm --module Clocks
```

`test-run` pokazuje postęp co sekundę; Ctrl-C prosi o zatrzymanie. Kod wyjścia
wynosi 0, gdy wszystkie zakończone testy zwracają `done` lub `ok`, a w innych
przypadkach 6. [Zasady testów](../common/scDefinitions/PROTOCOL.pl.md#testy-funkcjonalne)
opisują blokady, testy dostępne tylko w konsoli i świeżość statusu.

## Kasowanie i powtarzanie kalibracji VP37

Strona ECU ma też podkartę **Kalibracja VP37**. Pokazuje, czy nastawnik jest gotowy
do pracy ze skalibrowanym skokiem, wynik ostatniej próby przy starcie, skąd pochodzi
używany skok, jego MIN, MID i MAX oraz to, czy flash przechowuje referencję
na następny start. Położenia to częstotliwości Adjustometera poniżej jego
baseline, w Hz. Panel odświeża się co sekundę, gdy jest widoczny. Firmware
bez tych poleceń pokazuje w tym miejscu komunikat.

Oba przyciski proszą o potwierdzenie.

- **Kasuj zapisane min/mid/max** usuwa referencję z flasha. Pompa zachowuje
  bieżący skok do następnego startu, podczas którego zmierzy nowy. Najpierw
  zgaś silnik i zwolnij pedał. Przy nieruchomym wale i nieaktywnym napędzie
  ECU może na czas zapisu flash zamknąć zawór stop. Obroty wału, aktywny
  napęd, kalibracja lub test funkcjonalny blokują kasowanie.
- **Wymuś kalibrację** zamyka zawór stop, żeby zgasić pracujący silnik przed
  pierwszym przejazdem. Zawór pozostaje zamknięty przez wszystkie przejazdy,
  nawet jeśli wał nadal obraca się siłą rozpędu. Jeśli obroty utrzymują się
  do końca próby, ECU pozostawia zawór zamknięty i zeruje PWM nastawnika.
  Kolejny pomiar wykona po 500 ms bez zbocza z czujnika Halla. Po udanej
  wymuszonej kalibracji ponownie otwiera zawór przy nieruchomym wale.
  Zwykła kalibracja startowa dopuszcza pracę rozrusznika. Po wyczerpaniu
  prób napęd pozostaje wyłączony do następnej wymuszonej kalibracji albo
  startu.

W trakcie przejazdów ECU nie odpowiada, więc okno może na chwilę przystanąć,
gdy odpytanie trafi na przejazd. Panel pokazuje wtedy, że czeka, a wynik
wyświetla, gdy ECU znów odpowie. ECU odrzuca wymuszoną kalibrację, gdy inna
już trwa albo czeka na powtórzenie, oraz w czasie testu funkcjonalnego.
Przy długim wybiegu może upłynąć 90 s oczekiwania konfiguratora. Odśwież
stan, aby sprawdzić, czy ECU zakończyło powtórkę.

```bash
./build/serial-configurator-cli vp37-cal-status --module ECU
./build/serial-configurator-cli vp37-cal-clear --module ECU
./build/serial-configurator-cli vp37-cal-run --module ECU
```

`vp37-cal-run` czeka, aż ECU poda, jak skończyła się kalibracja. Kończy się
kodem 0 tylko wtedy, gdy pompa pracuje skalibrowana, w innym przypadku kodem 6.
[Kalibracja VP37](../common/scDefinitions/PROTOCOL.pl.md#kalibracja-vp37)
opisuje odpowiedzi i odmowy.

## Testy

```bash
./scripts/desktop-build.sh test
ctest --test-dir build -N
```

Pierwsze polecenie buduje i uruchamia testy; drugie tylko wyświetla listę.
Zakres obejmuje wybór urządzenia, wykrywanie, ramki i odpowiedzi,
uwierzytelnianie/kryptografię, manifesty, transakcje parametrów, GPS, testy
funkcjonalne, kalibrację VP37, terminy odpowiedzi i odtwarzanie sesji po
`HELLO_REQUIRED`.
Testy wgrywania używają mocka transportu i tymczasowych katalogów BOOTSEL/by-id;
nie potwierdzają wgrywania przez fizyczne USB. GTK dodaje testy paska postępu,
kart Tests i Kalibracja VP37, bieżących pomiarów Clocks, formularza daty
i godziny RTC_Clock,
końca sesji przy zamknięciu okna i dwukliku na module, także w locale C
i polskim.
Skrypt desktopowy, pełna bramka i CI używają tego samego runnera ekranu,
który przy braku ekranu uruchamia Xvfb. Brak Xvfb lub wymaganego locale
przerywa testy wskazań zamiast je pomijać.

CMake utrzymuje listę testów, w tym `serial-configurator-cli-selectors-tests`.
Zachowuj `-Wall -Wextra -Werror`. [Workflow CI](../../.github/workflows/serial-configurator-tests.yml)
buduje GUI/CLI, uruchamia testy, Valgrind i clang-tidy.

## Pakiet i edytor

```bash
./scripts/desktop-build.sh package
```

Pakiet trafia do `build/*.deb`. Instalacja dodaje **Fiesta USB Configurator**
do menu aplikacji z ikoną `scripts/icon.png`.

| Skrót | Zadanie VS Code | Działanie |
|---|---|---|
| Ctrl+Shift+1 | `Project: Build` | Konfiguracja i kompilacja. |
| Ctrl+Shift+2 | `Project: Upload` | Kompilacja i uruchomienie aplikacji. |
| Ctrl+Shift+5 | `Project: Test` | Kompilacja i CTest. |
| Ctrl+Shift+6 | `Project: Refresh IntelliSense` | Konfiguracja z `CMAKE_EXPORT_COMPILE_COMMANDS=ON` i odtworzenie `c_cpp_properties.json`. |
| Ctrl+Shift+7 | `Project: Clean` | Usunięcie `build/`. |

Skopiuj wpisy z `.vscode/keybindings.reference.json` do skrótów użytkownika
VS Code (`~/.config/Code/User/keybindings.json` w Linuksie).

## Mapa kodu

`src/ui/main.c` wywołuje `sc_app_run()`, a `sc_app.c` tworzy okno.
`sc_detection.c` wykrywa urządzenia w tle, `sc_module_details.c` rysuje
szczegóły, a `sc_flash_tab.c`, `sc_values_tab.c`, `sc_map_tab.c`,
`sc_tests_tab.c` i `sc_vp37_cal_tab.c` implementują odpowiednie widoki.

`src/core/sc_core.c` koordynuje wykrywanie i sesje. `sc_transport.c` korzysta
z portów szeregowych jhbase. Na Linuksie wykrywa moduły przez
`/dev/serial/by-id`, a transport Win32 wybiera porty COM według nazwy produktu
USB. `sc_flash.c`, `sc_gps.c`, `sc_tests.c`
i `sc_vp37_cal.c` implementują odpowiednie operacje, a `sc_text.c` i `sc_time.c` współdzielone
funkcje tekstowe i czasowe. `src/cli/sc_cli_main.c` kieruje polecenia do
sąsiednich modułów obsługi poleceń, wyboru urządzenia i formatowania wyników.
Czytnik manifestu w `src/common/firmware_manifest` obsługuje także bootstrap
Fiesty.
