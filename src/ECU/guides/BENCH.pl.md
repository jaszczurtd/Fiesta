# Praca z ECU na stanowisku

[English](BENCH.md) · [Uruchomienie ECU](../README.pl.md)

Przed użyciem poleceń wykonaj [przygotowanie i uruchomienie](../README.pl.md). Ten dokument
zbiera wariant firmware, zasady sesji testowej, interfejsy sprzętowe i zapis danych.

## Polecenia według zadania

Polecenia wysyła konsola właściciela portu. Nie otwieraj dodatkowego monitora obok działającego przechwytywania.

| Zadanie | Polecenie | Wynik / warunek |
| --- | --- | --- |
| Odczytać dostępne testy i parametry | `list`, `params` | Odczyt bez uruchamiania testu. |
| Włączyć nadzór sesji konsoli | `watch <ms>` | 1000-600000 ms; każda linia odnawia czas. Po restarcie nadzór jest wyłączony. |
| Zakończyć test | `stop` | Zakończenie testu i zwolnienie jego wyjść; ECU zeruje żądanie testu. |
| Zatrzymać napęd VP37 | `X` | Zatrzymuje pompę, a podczas kalibracji startowej także jej powtórki i oczekiwanie na zasilanie ECU. Pompa stoi do następnego startu albo wymuszonej kalibracji. |
| Skasować zapisaną referencję VP37 | `calclear` | Po 500 ms bez zbocza Halla, przy zakończonych testach, gotowy regulator może wstrzymać sterowanie w spoczynku przy zerowym PWM, zamknąć P7 i skasować rekord. Sprawdź odpowiedź `VP37 calclear: HAL_OK`. |
| Zadać pozycję spoczynkową | `S0` | Regulator dalej pracuje i może zapisywać kroki przy zerowym żądaniu. |
| Zapisać pełny przebieg | `B2`, potem `B0` | Początek i koniec strumienia; odbierz końcowy rekord i sprawdź kompletność. |

Gdy ECU kalibruje skok (przy starcie, między powtórkami albo w wymuszonej
kalibracji), rdzeń sterujący nie trzyma pompy. Konsola odrzuca wtedy
polecenia testów komunikatem `Test command refused: the controller does not
hold the output`. Nadal możesz użyć `help`, `list`, `params` i `X`.
Jeśli kalibracja lub jej powtórzenie są w toku, `calclear` zgłasza
`HAL_EBUSY`. Testy konfiguratora dostają w tym czasie `SC_NOT_READY BUSY`.

## Czytanie nastaw

Nazwy wyjaśniają rolę nastawy; symbole konsoli służą do jej zmiany. Definicje i zakresy
wszystkich nastaw należą do [vp37_tuning.c](../../common/vp37/vp37_tuning.c) oraz
[vp37_config.h](../../common/vp37/vp37_config.h).

| Nastawa | Symbol | Domyślnie / zakres | Kiedy wpływa na wynik |
| --- | --- | --- | --- |
| Limit fizycznego skoku | `X13` | 90%; powyżej 0 do 100% | Mapuje pełne żądanie na część skalibrowanego skoku. Nie zmienia fizycznej skali map. |
| Pomoc podczas zejścia | `X25` | Wyłączona; 0 lub 1 | Opcja badawcza wycofująca nadmiar całki przy zejściu. |
| Zachowana korekta zejścia | `X26` | 0,4; od 0,25 do 0,75 | Przy aktywnym `X25`, jeśli brak wyuczonej korekty dla celu. To udział korekty, bez jednostki. |

[Opis sterowania](CONTROL.pl.md) wyjaśnia skalę położenia, człony regulatora i zależności tych opcji.

## Obraz stanowiskowy i sprzęt

Testy istnieją tylko w obrazie BENCH zadeklarowanym w
[hal_project_config.h](../hal_project_config.h) przez `ECU_FUNCTIONAL_TESTS_ENABLED=1`.
Konfiguracja HAL współdzielona z testami hostowymi jest w
[ecu_hal_config.h](../ecu_hal_config.h); deklarację wariantu HAL czyta wyłącznie
z `hal_project_config.h`. W VS Code wybierz `Project: Build variant: BENCH`
lub `Project: Upload variant: BENCH`. Obraz trafia do
`src/ECU/.build/rp2350-arm/rp2350-plus/variants/BENCH/`, a dla montażu
RP2040-Plus pod `.build/rp2040/rp2040-plus/`. Zadania bez wariantu dają obraz
samochodu. Odpowiedniki CLI podaje [instrukcja kompilacji](../../../doc/BUILDING.pl.md).

W `BENCH` opcja `ECU_SC_TESTS_RPM_INTERLOCK` ma domyślnie wartość `0`,
więc testy konfiguratora mogą działać przy RPM podawanym z generatora.
Ustawienie `1` odrzuca lub zatrzymuje testy konfiguratora powyżej
`ECU_SC_TESTS_RPM_LIMIT` rpm. Przy obu ustawieniach ECU egzekwuje limit
5000 obr./min dla VP37. Opcjonalny próg testów dotyczy wyłącznie
konfiguratora. Szczegóły podają [zasady testów funkcjonalnych](../../common/scDefinitions/PROTOCOL.pl.md#testy-funkcjonalne).

Testy z konsoli mają opcjonalny nadzór. `watch <ms>` uzbraja go z limitem
1000-600000 ms: gdy przez ten czas nie przyjdzie żadna linia konsoli,
działający test z konsoli zatrzymuje się z wynikiem `host_lost`, a zadanie
wraca do zera, jak przy teście konfiguratora po utracie hosta. Każda linia
konsoli odnawia nadzór, samo `watch` odnawia go i podaje limit, `watch 0`
wyłącza, a po restarcie firmware jest wyłączony. Narzędzie stanowiska, które
trzyma port, uzbraja nadzór na początku nagrania i odnawia go w czasie pracy;
zabity collector lub odłączony kabel zostawia wtedy nastawnik na ostatnim
zadaniu tylko do upływu limitu. `G` nadal auto-zeruje pojedynczy postój `S`.

Jednorazowe czynności DTC i KV wykonuje rdzeń 0. Rdzeń sterowania nadal
obsługuje VP37 i przesuwa sekwencję testów po publikacji wyniku.
Zatrzymanie testu anuluje czynność, która jeszcze nie zaczęła się wykonywać.
`run kv` zapisuje tak jak każdy zapis pamięci pracującego ECU: gotowa pompa
w spoczynku zamyka na czas zapisu zawór stop i otwiera go ponownie. Flash
blokuje tylko test, który steruje zadaniem.
`run dtc` podaje `ok`, gdy U0073 (`DTC_CAN_BUS_FAULT`) jest aktywny
z detalem transmisji RPM (`DTC_DETAIL_CAN_TX_RPM`), albo `failed`
w pozostałych przypadkach. Wynik sprawdza stan w pamięci zaraz po
wstrzyknięciu błędu; nie potwierdza zapisu trwałego po restarcie.
Odczytaj kod przez OBD, po próbie skasuj DTC i ponów odczyt,
aby potwierdzić skasowanie.
Polecenia odczytu `list` i `params` również drukuje rdzeń konsoli, gdy
callback portu szeregowego zwolni tymczasowe wyciszenie debug.
Komunikaty startu, zatrzymania i wyniku testu trafiają tam przez ograniczoną
kolejkę. Ich wydruk nie blokuje sterowania na mutex debug. Przepełnienie jest
zgłaszane; zatrzymanie nastawnika nadal działa.

Diagnostyka VP37 i odpowiedzi na polecenia przechodzą na rdzeń 0 jako rekordy
o stałym rozmiarze, bez formatowania i oczekiwania na port na rdzeniu 1.
Rdzeń 0 formatuje je do bufora nadawczego HAL o pojemności 4096 bajtów
i opróżnia go z limitem bajtów. Pojedyncza próba wykorzystuje tylko dostępną
od razu pojemność transportu; częściowy zapis zachowuje pozycję do następnej
próby. Sterowanie nie czeka na odbiorcę USB. Liczniki przepełnień wskazują
odrzuconą diagnostykę. Eksport kalibracji i skończonego śladu zachowuje próbki,
dopóki konsola nie ma miejsca, więc ich dostarczenie może opóźniać się względem
sterowania. Linie kroków testu mają czas MCU `us` i sekwencję `seq`; analiza
używa czasu zdarzenia również wtedy, gdy host odbierze ogłoszenie kroku po
jego telemetrii.

[device_tree.json](../device_tree.json) przypisuje piny i adresy. Montaże
`rp2350-plus` (Waveshare RP2350-Plus, domyślny) i `rp2040-plus` (Waveshare
RP2040-Plus) mają wspólne PCB i okablowanie; wybiera je `--assembly` lub
wybór montażu w VS Code. Interfejsy:

- **I²C:** ECU master na dwóch magistralach. I²C0 (GP0/GP1, 400 kHz) obsługuje
  tylko Adjustometer `0x57`. Na I²C1 (GP2/GP3) pracuje ekspander przekaźników
  PCF8574 `0x20` ze znamionowymi 100 kHz; typ HAL `nxp,pcf8574` odrzuca
  szybszy zegar w kontroli drzewa. Zapis ekspandera korzysta z blokady I²C1,
  a odczyt położenia z blokady I²C0.
- **SPI:** dwa MCP2515, CAN0 dla samochodu, CAN1 dla OBD-II.
- **ADC:** sześć wejść przez HC4051 (temperatury płynu, oleju i powietrza,
  przepustnica, paliwo, ciśnienie dolotu), zasilanie oraz bocznik VP37 na
  GPIO26 zarezerwowanym dla tego pomiaru. Skan prądu VP37 zajmuje ADC;
  pozostałe odczyty analogowe korzystają wtedy z jego bufora.
- **PWM:** VP37 i N75; **GPIO:** kontrolka DPF; **przerwanie GPIO:** Hall
  silnika. Każda komenda PWM zajmuje koniec okresu, gdzie pomiar prądu VP37
  oczekuje końca przewodzenia. Polaryzację pinów ustala właściwość `activeLow`
  węzłów `vp37` i `turbo`: false dla nieodwracających driverów TC4427 PCB 3,
  więc `pwm_init()` odwraca te wyjścia PWM przez `hal_pwm_freq_set_inverted()`.
- **EEPROM emulowany we flash:** DTC i ustawienia.

## Telemetria

Pola pętli prądowej: `cen` (włączenie), `cuse` (świeży dopasowany pomiar),
`ctar` (ostatni cel w A), `cref` (cel historyczny w A), `cerr` (historyczny
cel minus prąd ON w A), `cpwm` (nominalna korekta) i `cage` (wiek środka ON
w µs). Występują też w IPULSE z `latch`, `lp`, `lduty` i `lv`: odtworzonym
czasem zatrzaśnięcia, okresem, wypełnieniem i poprawnością. `dma`, `take`
i `reduce` to czasy MCU zakończenia DMA, zachowania i redukcji;
`reduce - (us + on)` określa opóźnienie dostarczenia po końcu ON.

Stanowiskowe IWAVE, najwyżej co 100 ms, używają identyfikatora `us` IPULSE
i podają osiem średnich ON w kolejności czasowej z czasami próbek.
Pomijają marginesy przy zboczach i nie mierzą zaniku prądu swobodnego.
`gl` zlicza odrzucone zakłócenia bramki od resetu historii. Obraz stanowiskowy
przyjmuje `C0`/`C1` do porównania sprzężenia wyłączonego i włączonego przez
jedno API położenia. Test modelu elektrycznego nie potwierdza stabilności
mechanicznej; postoje u góry i ruch wymagają walidacji sprzętowej.

`min` i `max` w `VP37 CFG` to granice skoku w jednostkach skoku, po
kalibracji 0 i 8192; `tar`, `des`, `adj` i `err` w `VP37 C` używają tych
samych jednostek. `smin` i `smax` to obowiązujące końce na skali czujnika.
Są równe `calmin` i `calmax`, bo końce nie zmieniają się z temperaturą, jak
wyjaśnia [opis sterowania](CONTROL.pl.md#skalibrowany-skok-i-temperatura-paliwa).
`hz` i `hzraw` pozostają surowymi wartościami ramki: położenie na skali
czujnika to 32768 minus `hz`. `calmin` i `calmax` podają granice osi na skali
czujnika przy `calft` w °C (pole ma znaczenie przy `calftok:1`). `calsrc` przyjmuje `measured` dla osi z jednego
przejazdu, `learned` dla uśrednionej referencji osadzonej w zmierzonym
punkcie powrotu oraz `reused` dla referencji z flasha osadzonej w
zmierzonym punkcie startowym. `refrest` i `reftop` podają częstotliwości
referencji na skali czujnika, a `refft10` ich temperaturę paliwa
w dziesiątych stopnia. Przy `measured` te trzy pola mają wartość zero.
Wszystkie położenia mają znak. Rekordy kalibracji
(`VP37 CAL`, `VP37 calibration:`) podają skalę czujnika, na której mierzą.

BENCH ECU uruchamia [tę samą kalibrację](CONTROL.pl.md#start-z-zapisaną-kalibracją)
co obraz samochodowy. Aby nagrać pełną kalibrację, wyślij `S0`, `stop` i `X`.
Zatrzymaj generator RPM, odczekaj co najmniej 500 ms od ostatniego zbocza
Halla i wyślij `calclear`. Po odpowiedzi `VP37 calclear: HAL_OK` nagraj
restart. Aby ECU zapisało nową referencję we flashu, pozostaw generator
wyłączony do końca kalibracji. Podczas przejazdu ECU może wyznaczyć skok
w RAM także przy włączonym generatorze. Przy automatycznym starcie ECU
może otworzyć zawór przy sygnale do 5000 obr./min. Powyżej tej prędkości
zgłasza P0219 i odcina paliwo. Jeśli wywołasz `SC_VP37_CAL_RUN`
w konfiguratorze i generator nadal pracuje przy końcowym sprawdzeniu,
zawór pozostanie zamknięty, a próba zakończy się wynikiem `interrupted`.
Wyłącz generator, aby ECU mogło ponowić próbę. Od ostatniego zbocza Halla
musi minąć 500 ms, a od końca poprzedniej próby co najmniej sekunda.

## Zapis kalibracji i przebiegu

Obraz BENCH zachowuje wszystkie próbki z okien startu, MIN, MAX i powrotu.
Po połączeniu USB linie `VP37 CAL` przekazują próbki MIN i MAX, a
`VP37 CAL REFERENCE` próbki `phase:START` i `phase:RETURN`. Linie podają
położenie ze znakiem, którego używa estymator (`adj`, baseline minus
częstotliwość filtrowana), częstotliwość surową i filtrowaną, baseline, numer
próbki, oba zegary, świeżość, status, zadane PWM, napięcie w 0,1 V,
temperaturę paliwa w stopniach C oraz wartość bezwzględną z podtrzymaniem
zera publikowaną przez Adjustometer (`p`). Każde `VP37 CAL END` podaje
liczbę próbek MIN/MAX, zmierzone końce (zero dla końca, który się nie ustalił, więc czytaj
`minok` i `maxok`), poprawność wyniku, ewentualne przepełnienie bufora
i temperaturę przejazdu (`calft`, `calftok`). `rest_samples`, `restok`,
`rest` i `return_end` opisują okno powrotu. `VP37 CAL REFERENCE END`
podsumowuje pasywne okno startowe. Oba rekordy końcowe podają `calsrc`,
zainstalowaną oś `axismin`, `axismid`, `axismax` i wartości referencji po
wybraniu osi. `calsrc:none` oznacza, że okno nie dało ostatecznej osi.
Do rejestru zmierzonych skoków używaj MIN i MAX z `VP37 CAL END`.
`CFG` z `calsrc:reused` opisuje restart z tą samą referencją.

Parametry okien i timeoutu definiuje `vp37_config.h`. Kalibracja zapisuje
położenie i napięcie zasilania. Pozostałe tryby nagrywania korzystają z
tej samej pamięci i są dostępne po wysłaniu eksportu kalibracji.
Ponowna próba startu zachowuje własne próbki. Gdy zastępuje częściowo
wysłany eksport, konsola zgłasza `VP37 CAL REFERENCE interrupted:startup_retry`.

Do metryk całego przebiegu służą `B2`, które rozpoczyna strumień, oraz `B0`,
które go kończy. Rdzeń sterowania zapisuje każdy krok w buforze śladu,
a rdzeń konsoli odbiera go na bieżąco jako linie `VP37 N`. `B` i `B1`
zachowują tryby skończonego nagrania; kalibracja i wszystkie tryby nagrywania
korzystają z tej samej pamięci. Konsola nadal drukuje `VP37 C` do nadzoru.
Odbiera `N` w każdym obiegu swojej pętli, niezależnie od interwału raportu C,
z budżetem formatowania 20 ms na obieg. Zostawia w TX miejsce na odpowiedzi
na komendy i zachowuje złożoną linię, aż kolejka ją przyjmie. Poll portu
wysyła dostępne bajty bez czekania na miejsce w USB.
Każda linia `N` zawiera CRLF i trafia do kolejki w jednym zapisie bez
prefiksu debugowego `ECU:`, co usuwa osobne transfery USB prefiksu i końca
linii.

Okna metryk wyznaczaj według czasu MCU `us` i kolejnych numerów kroków `n`,
nie według chwili odbioru buforowanej linii na hoście. `VP37 STREAM END`
podaje czasy nagrania, liczbę próbek, numery pierwszego i ostatniego kroku
oraz `overflow`. Odrzucaj niekompletne nagrania, luki w numeracji,
niezgodność liczby próbek i przepełnienie. Zapis nie czeka na USB: gdy
odbiorca nie nadąża, nagranie kończy się z `overflow:1`. Zatrzymanie pompy
również kończy strumień; `S0` zachowuje zapis kroków sterowania w spoczynku.
Odbierz rekord końcowy przed kolejnym nagraniem lub zamknięciem collectora.

Każda próbka `N` zawiera zadane i rampowane położenie, feedback, czasy,
liczbę próbek R (`rn`), aktywność kompensacji R (`ruse`) oraz mnożnik
termiczny (`tsc10000`, mnożnik razy 10000). `thr10` podaje żądanie w dziesiątych
częściach procenta. Konsola składa całą linię N przed wysłaniem jej do USB.
Ostatni skan prądu dostarcza `latch`, `lp` i `lv`;
`cmd_us` ma znaczenie tylko przy `match:1`. Te obserwacje mogą poprzedzać
zapisany krok i same nie identyfikują pierwszego zatrzasku PWM po komendzie.
Przez całe nagranie utrzymuj dotychczasowe guardy oparte na C.
