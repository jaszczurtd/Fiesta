# VP37 Adjustometer

[English](README.md) · [Architektura](../../ARCHITECTURE.pl.md)

Czujnik położenia nastawnika pompy VP37, przekazujący do ECU przez I2C
położenie wyznaczone ze stosunku cewek czujnika.

## Zasilanie i kolejność startu

1. Sprawdź [połączenia płytki](../../Fiesta_pcbs/vp37_adjustometer/adjustometer/README.pl.md). Płytka potrzebuje 5 V. Wejście 12 V zasila tylko pomiar napięcia zasilania, który służy diagnostyce; pomiar położenia działa bez niego. Masa musi być wspólna; odłącz zewnętrzne 5 V przed zasileniem modułu przez USB.
2. Uruchom lub zresetuj Adjustometer. Gotowość zgłasza po kilku milisekundach, w dowolnym położeniu nastawnika.
3. Zresetuj ECU, które rozpocznie kalibrację skoku.

Otwarcie lub zamknięcie USB CDC może zresetować płytkę; wtedy zachowaj tę samą kolejność.
Brak sygnału zeruje publikowany pomiar, więc samo zero nie potwierdza poprawnego sprzężenia.
Sprawdzaj również status i świeżość.

## Odczyt LED

Utrata sygnału ma pierwszeństwo: LED miga czerwono z częstotliwością 4 Hz.
Bez błędów świeci zielono z połową jasności. Przy błędach co 500 ms przechodzi
przez aktywne warunki: fiolet dla temperatury paliwa, żółty dla napięcia,
czerwony po 2 sekundach bez transakcji I2C, a na końcu zielony heartbeat.

## Build firmware

Przygotuj środowisko według [instrukcji kompilacji](../../doc/BUILDING.pl.md), a następnie
otwórz folder `src/Adjustometer`. Zadanie `Project: Build` buduje firmware, a `Project:
Upload` sprawdza tożsamość modułu i wgrywa obraz. Dla płytki już w BOOTSEL wybierz zamiast
niego `Project: Upload (UF2 / BOOTSEL)`.

Moduł ma w `device_tree.json` dwa montaże: domyślny `rp2040-zero` oraz `rp2350-zero` dla
RP2350-Zero w tym samym gnieździe. Drugi wybierasz przez `--assembly`, jak pokazuje instrukcja
builda.

Przy zmianie częstotliwości PWM zbuduj zgodne obrazy ECU i Adjustometera. Manifest dla
SerialConfiguratora przygotuj osobno według instrukcji builda. Monitor portu używa USB CDC;
pamiętaj o kolejności resetów powyżej.

## Pomiar

Ten firmware pasuje do płytki, która steruje cewkami czujnika bezpośrednio (schemat
w `Fiesta_pcbs/vp37_adjustometer/`). Nie działa na wcześniejszej płytce z generatorem.

Firmware podaje na oba końce cewek czujnika pompy prostokąt 12,019 kHz
w przeciwfazie. Skan ADC próbkuje jeden sterowany koniec i punkt wspólny cewek.
Sterowany koniec dochodzi do przetwornika przez dzielnik; `EXCITATION_DIVIDER_NUM`
i `EXCITATION_DIVIDER_DEN` w `hardwareConfig.h` go odwracają i muszą pasować
do rezystorów na płytce, inaczej kontrola średnich opisana niżej odrzuca każde
okno. Firmware wykrywa oba sygnały na częstotliwości wzbudzenia i dzieli wskaz punktu
wspólnego przez wskaz sterowanego końca. Pierścień zwarty przesuwa ten zespolony
stosunek po prostej, więc położeniem jest rzut stosunku na tę prostą
(`ADJUSTOMETER_DETECTION_AXIS_DEG`). Amplituda wzbudzenia, napięcie zasilania
i wszystko, co wspólne dla obu węzłów, skraca się w stosunku. Składowa
w poprzek prostej nie zmienia położenia; log diagnostyczny pokazuje ją jako `x`.

Przetwornik bierze przez DMA na zmianę sterowany koniec i punkt wspólny,
próbkę każdego co 4 us; każda konwersja służy położeniu. W jednym oknie
uśredniania mieści się 60 okresów wzbudzenia w 1248 próbkach, więc okres trwa
20,8 próbki, a chwile próbkowania odwiedzają 104 równo rozłożone miejsca
okresu, zanim się powtórzą. Blok skanu z 208 próbek mieści dwa takie cykle.
Całe cykle odrzucają średnią wejść i harmoniczne, które przy całkowitej
liczbie próbek na okres nakładałyby się na częstotliwość wzbudzenia. Każdy
blok jest odniesiony do własnej fazy wzbudzenia, więc wynik nie zależy od
fazy, w której akurat wystartowały PWM i przetwornik.

Temperatura paliwa i napięcie zasilania dzielą przetwornik ze skanem. Co
`ADJUSTOMETER_AUX_PERIOD_MS` (250 ms) skan zatrzymuje się na mniej niż jeden
blok, firmware czyta oba wejścia, a nowy skan rusza na siatce czasu
poprzedniego.

Stosunek nie jest proporcjonalny do drogi pierścienia. Stałe
`ADJUSTOMETER_AXIS_*` w `config.h` wyginają oś położenia między krańcami skoku
tak, żeby odpowiadała skali wcześniejszej płytki z generatorem, a mapy
i nastawy ECU odnosiły się do tych samych położeń fizycznych.
`ADJUSTOMETER_COUNTS_PER_UNIT` ustala skalę: domyślnie skok ma około 8200
jednostek, blisko tego, co wcześniej dawał w hercach. Stałe pochodzą z jednej pompy na
stanowisku; inny czujnik może wymagać własnych.

Ramka danych niesie położenie w polach częstotliwości jako 32768 minus
położenie. Pole filtrowane obejmuje sześć ostatnich bloków skanu, czyli jeden
okres napędu VP37 (`ADJUSTOMETER_PWM_FILTER_US`, domyślnie jeden okres
`VP37_PWM_FREQUENCY_HZ` z `src/common/vp37_drive_config.h`, wspólnego z ECU).
Uśrednianie po okresie napędu znosi tętnienie, które PWM nakłada na nastawnik,
oraz harmoniczne napędu przenikające na przewody czujnika w pobliżu
częstotliwości wzbudzenia. Pole surowe obejmuje nowszą połowę okna, 2,5 ms,
i ich nie znosi. Nowy wynik pojawia się z każdym blokiem, co 0,83 ms.
Zmianę częstotliwości napędu trzeba podać obu buildom firmware. Pole baseline
ma stałą wartość 32768. ECU i VP37TestBench biorą położenie jako baseline minus
wartość filtrowana; `PULSE` to moduł tej różnicy i pozostaje wartością
diagnostyczną. Kalibracja i kompensacja napędu należą do ECU.

`ADJUSTOMETER_FEEDBACK_MIN_PUBLISH_MS` pozwala ustalić minimalny odstęp publikacji I2C;
domyślnie wynosi zero, a zmiany statusu są publikowane od razu. Snapshot w HAL zapewnia
spójność odczytu I2C podczas publikacji nowych pomiarów.

Moduł nie odwzorowuje elektroniki OEM ani nie podaje dawki w mg/skok. Temperatura
paliwa i napięcie są raportowane osobno; nie zmieniają położenia.

Bieżący ECU wymaga
30-bajtowego bloku `0x17..0x34`. Oba moduły muszą go obsługiwać.

## Start i poprawność sygnału

Wzbudzenie i skan startują zaraz po rejestrach I2C, bez rozgrzewki, a nastawnik
może stać w dowolnym położeniu. `BASELINE_PENDING` gaśnie z pierwszym ważnym
oknem, około 6 ms po starcie, i już nie wraca.

Okno jest ważne przy trzech warunkach: amplituda sterowanego końca mieści się
między `ADJUSTOMETER_EXCITATION_MIN` a `ADJUSTOMETER_EXCITATION_MAX`, średnie
obu węzłów zgadzają się w granicach `ADJUSTOMETER_MEAN_MISMATCH_MAX`, a moduł
stosunku pozostaje poniżej 0,9. Razem wykrywają zatrzymane wzbudzenie, przerwany
przewód punktu wspólnego, który zostawia ten pin w połowie zasilania, oraz
przerwane albo zwarte uzwojenie, przy którym jeden koniec zmienia się w całym
zakresie zasilania albo punkt wspólny idzie za nim. Progi z `config.h` pochodzą
z nagrań jednej pompy na stanowisku; log diagnostyczny pokazuje amplitudę jako `e`.

Nieważne okno albo 10 ms bez nowego ważnego okna ustawia `SIGNAL_LOST` i zeruje
`PULSE`. Zamiast bloku skanu pominiętego przez firmware w oknie zostaje blok
z poprzedniego okresu napędu, więc wyniki napływają dalej, a tętnienie napędu
nadal się znosi. Przerwa na wejścia pomocnicze kosztuje w ten sposób jeden
blok. Przerwa trzech bloków zaczyna okno od nowa, a ostatnia próbka pozostaje
opublikowana.
Po usterce położenie wraca jedno okno po pierwszym dobrym bloku. Błąd skanu wznawia pomiar po 100 ms. Odbiorca musi
sprawdzać status i świeżość.

## I2C i czujniki pomocnicze

Adres slave to `0x57`; ECU używa 400 kHz. Bloki feedbacku i diagnostyki są
publikowane atomowo. `HAL_ENABLE_I2C_SLAVE_SNAPSHOT` utrwala mapę na czas
odczytu; znaczniki sekwencji i kontrola świeżości w ECU pozostają aktywne. Wspólne definicje znajdują się w
[adjustometer_protocol.h](../common/adjustometer_protocol.h).

| Rejestry | Przeznaczenie |
| --- | --- |
| `0x00..0x04` | Zarezerwowane; bez danych pomiarowych. |
| `0x05..0x12` | Spójna diagnostyka w wersji 2: wartość położenia po filtrze, baseline, temperatura RP2040 i flagi poprawności. |
| `0x13..0x16` | Zarezerwowane. |
| `0x17..0x34` | Spójne dane regulatora, w tym surowa wartość położenia i aktualność pomiaru. |

ECU i VP37TestBench przyjmują ramki sterowania w wersjach 1 i 2 pod `0x17`.
Adjustometer wysyła wersję 2. Najpierw zaktualizuj ECU lub VP37TestBench:
starszy odbiornik odrzuca nową ramkę. Wersja 2 zachowuje układ 30 bajtów,
a w bajcie 5 zapisuje temperaturę w stopniach C plus 40 (`-20 C` daje `20`).
Wersja 1 przechowuje stopnie C bez znaku. Pięciobajtowy odczyt nie jest już
obsługiwany. Czytnik diagnostyki
wymaga wersji 2 i oblicza odchylenie ze znakiem jako wartość po filtrze
minus baseline z tego samego odczytu. Odrzucenie innej wersji diagnostyki
nie wpływa na odczyt ramki sterowania.

Czytnik VP37 pobiera `0x05..0x34` w jednej transakcji obejmującej 48 bajtów
i zachowuje pola diagnostyczne obok szybkiego sprzężenia. Raporty konsoli
korzystają z tych zapisanych danych. Pozycję, częstotliwości, status i świeżość
dostarcza wyłącznie szybka ramka; błędna diagnostyka nie ponawia transferu.

Czytnik przyznaje próbce 20 ms ważności, uwzględniając zgłoszony wiek przy
publikacji, cały odczyt I2C i dalszy upływ czasu ECU. Kolejne odczyty tej samej
próbki nie odnawiają limitu; późniejsza publikacja z większym wiekiem może go
skrócić. Pole `ageUs` nadal podaje wiek przy publikacji. Niezsynchronizowane
zegary nie pozwalają ustalić opóźnienia między publikacją a pierwszym odczytem,
więc ta kontrola nie mierzy całego czasu od pomiaru do użycia danych.

Pomiar temperatury paliwa obejmuje od -40 do 120 C, również zero. Bit
`FUEL_TEMP_BROKEN` natychmiast oznacza błąd odczytu lub wartość poza zakresem.
Pole liczbowe zachowuje ostatnią poprawną temperaturę (zero przed pierwszą
poprawną próbką), więc zawsze sprawdzaj status. Po odzyskaniu pomiaru filtr
zaczyna od pierwszej poprawnej próbki. Zakres pomiaru nie potwierdza działania
regulatora na zimnej pompie. Przy 0 C i poniżej ECU zachowuje ostatni mnożnik
kompensacji, po starcie równy 1, oraz niższy limit dodatniej korekty regulatora.

Napięcie jest kodowane w 0,1 V.
Dzielnik `47k / 10k` ogranicza pomiar ADC do około 18,8 V przy zakresie 3,3 V,
choć pole protokołu mieści 25,5 V. Osobny EMA dla ADC nadaje nowej próbce wagę 1/8.
Przeliczenie zakłada 3,3 V, a odniesieniem ADC jest własny stabilizator modułu,
więc napięcie zawiera tolerancję tego stabilizatora. ECU używa go do
diagnostyki; napęd nastawnika skaluje własny dzielnik ECU i tylko on decyduje,
czy może ruszyć kalibracja startowa. `VOLTAGE_BAD` jedynie informuje.

| Maska statusu | Znaczenie |
| --- | --- |
| `0x01` | `SIGNAL_LOST`: brak ważnego pomiaru położenia. |
| `0x02` | `FUEL_TEMP_BROKEN`: niewiarygodny odczyt NTC. |
| `0x04` | `BASELINE_PENDING`: nie opublikowano jeszcze ważnego okna. |
| `0x08` | `VOLTAGE_BAD`: napięcie poza 8-15 V. |

Bity mogą występować razem. Bity 0, 1 i 2 diagnostycznego `EXT_FLAGS` oznaczają
poprawny sygnał, baseline/odchylenie ze znakiem i temperaturę układu. W logu ECU
`VP37 ADJ` zapis `ext:1 fl:0x07` oznacza udany spójny odczyt rozszerzenia
z trzema poprawnymi pomiarami. Ta próbka jest niezależna od odczytu regulatora.

## Podział pracy między rdzenie

Core 0 inicjalizuje czujniki, odbiera każdy gotowy blok skanu, co 0,83 ms, czyta wejścia
pomocnicze między dwoma skanami i publikuje szybkie dane. Core 1 przelicza te odczyty,
co 10 ms publikuje rozszerzenie diagnostyczne, obsługuje LED i USB. Logi odświeża co 250 ms.
Skan zajmuje przetwornik, więc temperatura układu jest zgłaszana jako niedostępna. Zapis USB ma zerowy timeout i może pomijać tekst, jeśli host
nie odbiera danych; publikacja pomiaru działa niezależnie.

## Kod i testy

| Pliki | Odpowiedzialność |
| --- | --- |
| `adjustometer_ratio.c / adjustometer_ratio.h` | Detekcja synchroniczna stosunku cewek z ramek skanu, oś położenia i kontrola wiarygodności. |
| `sensors.c / sensors.h` | Wzbudzenie cewek, skan ADC, okno uśredniania, pomocnicze ADC i spójny pomiar w pamięci. |
| `telemetry.c / telemetry.h` | Publikacja spójnych bloków pomiaru i diagnostyki I2C. |
| `start.c / start.h` | Przenośny start aplikacji i praca rdzeni. |
| `led.c / led.h` | Sygnalizacja statusu. |
| `device_tree.json` | Płytka, piny, magistrala ECU i dioda statusu. |
| `config.h`, `hardwareConfig.h` | Czasy, progi i parametry analogowe. |
| `../common/adjustometer_feedback.h` | Wspólna reprezentacja pomiaru i kodowanie protokołu. |

Testy hostowe sprawdzają wyznaczanie położenia, usterki okablowania, obsługę okna, utratę sygnału, LED
i przeplatanie odczytów z publikacją rejestrów. Testy ECU obejmują dekodowanie,
aktualność próbek, zawijanie czasu, ponowienia i wyłączenie sterowania.

```bash
src/JaszczurHAL/scripts/jh --version
cmake -S src/Adjustometer -B src/Adjustometer/build_test
cmake --build src/Adjustometer/build_test --parallel
ctest --test-dir src/Adjustometer/build_test --output-on-failure
```

## Licencja

Copyright (c) 2026 Marcin Jaszczur Kielesiński (jaszczurtd), jaszczurtd(at)tlen.pl

Permission is hereby granted, free of charge, to any person obtaining a copy of this
software, hardware designs, and associated documentation files (the "Project"), to deal in
the Project without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Project, subject to
the following conditions:

**Attribution requirement:** All copies, modified versions, and redistributions of the
Project - in whole or in part - must prominently include the following attribution in all
source files, documentation, and any accompanying materials:

> Original author: **Marcin Jaszczur Kielesiński** (jaszczurtd), jaszczurtd(at)tlen.pl

This attribution must not be removed, obscured, or altered in any way.

THE PROJECT IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE PROJECT OR THE USE OR OTHER DEALINGS IN THE PROJECT.
