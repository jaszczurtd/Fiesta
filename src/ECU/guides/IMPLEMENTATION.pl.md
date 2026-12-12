# Implementacja ECU

[English](IMPLEMENTATION.md) · [Uruchomienie ECU](../README.pl.md)

## Wykonanie i synchronizacja

- **Rdzeń 0** wykonuje pętlę główną: timery programowe, CAN, OBD-II,
  przekaźniki, zapis DTC i sesję konfiguratora.
- **Rdzeń 1** obsługuje sterowanie VP37, przerwanie RPM i turbinę.

Nie ma RTOS. `start.c` instaluje tabelę par `(period, callback)`, wykonywanych
przez rdzeń 0 od około 10 ms dla szybkich odczytów do sekundy dla obsługi
okresowej. VP37 należy do rdzenia 1. Kroki sterowania biegną po stałej
siatce okresów `pidTimeUpdate`: spóźniony start nie przesuwa następnego
terminu, a start spóźniony o cały okres zaczyna nową siatkę zamiast serii
kroków nadrabiających. W oknie `CORE1_VP37_GUARD_US` przed terminem rdzeń 1
nie zaczyna innej pracy (turbina, RPM, zadanie testu) i czeka na termin
z RAM, aby pozostała praca nie opóźniła kroku. Po osiągnięciu terminu
rdzeń obsługuje także zadanie i polecenia zatrzymania. Dzięki temu przeciążona
pętla pozostaje dostępna, gdy zadany okres jest krótszy od wykonywanej pracy;
nie oznacza to osiągnięcia tego okresu. Testy stanowiskowe zapisują
ogłoszenia kroków na rdzeniu 1, a drukuje je rdzeń 0, razem z potwierdzeniami
resetu nastaw, ręcznego zadania i nadzoru konsoli. Odpowiedzi na ręczne zadanie
i `watch` zachowują wartości przyjęte przez sterowanie; formatowanie i zapis
USB wykonuje rdzeń 0. Zadanie testu działa bez oczekiwania na ogłoszenie.
Ogłoszenie zawiera czas zdarzenia `us` i sekwencję `seq`; opóźniony wydruk
należy wiązać z telemetrią według czasu MCU, a nie chwili odbioru przez hosta.
Każdy krok publikuje
stan za licznikiem sekwencji; rdzeń 0 kopiuje go bez blokady. Słowa danych są zapisywane
i odczytywane atomowo z porządkiem relaxed, więc kopia nakładająca się na
publikację zostaje odrzucona bez wyścigu danych. Sterowanie nie czeka na
telemetrię ani aktualizację wartości globalnych.

Sterownik PWM nie potrafi wytworzyć dokładnie okresu siatki sterowania, więc
swobodna siatka przesuwałaby się przez cały okres PWM (około 40 µs na sekundę
przy 200 Hz), a komenda czekałaby na zatrzask od zera do 5 ms. Siatka podąża
więc za zatrzaskiem mierzonym w skanie prądu: każdy krok przesuwa następny
termin najwyżej o `VP37_LATCH_LOCK_STEP_US`. Blokada trzyma początek odczytu
położenia `VP37_LATCH_LOCK_SAMPLE_LEAD_US` przed zatrzaskiem, czyli przy
opóźnieniu sprzężenia, dla którego dobrano nastawy, a zapis PWM co najmniej
`VP37_LATCH_LOCK_LEAD_US` przed nim. Szybszy krok, na przykład z kodem w SRAM,
zapisuje więc wcześniej, zamiast później czytać. Krok zbyt wolny na tę
odległość zachowuje najkrótsze wyprzedzenie zapisu i nadal trafia w swój
zatrzask. Czas od odczytu do zapisu to średnia krocząca z kroków z napędem,
więc pojedynczy wolny krok przesuwa fazę tylko trochę. Telemetria
stanowiskowa podaje wymagane wyprzedzenie zapisu, uśredniony czas od odczytu
do zapisu i ostatni błąd wyprzedzenia jako `lklead`, `lkproc` i `lkerr`
w linii `CFG`. Blokada uczy się też różnicy
okresów i stosuje ją dalej, gdy nastawnik jest zwolniony i zatrzasku nie widać.
Działa tylko wtedy, gdy okres sterowania równa się okresowi PWM; przy innym
okresie stanowiskowym albo wyłączonym skanie prądu siatka działa bez synchronizacji z zatrzaskiem PWM.

Telemetria stanowiskowa czeka na rdzeniu 0 na zakończenie kroku przed
formatowaniem raportu: pobieranie kodu z flash na tym rdzeniu wydłużało krok
średnio o około 300 µs. Bufor śladu zmienia właściciela przez jeden atomowy
stan. Zatrzask PCF8574 i menedżer DTC z pamięcią chronią muteksy. Zatrzask
trzyma bajt zadany przez ECU: odczyt pinu go nie zmienia, a bajt, którego
ekspander nie przyjął, ECU wysyła ponownie w każdym takcie średniej
częstotliwości, aż zostanie przyjęty. Przekaźnik wyłączony w czasie błędu
magistrali i tak się więc wyłączy. Adjustometer ma własną magistralę I²C,
a jego transfery biorą tylko blokadę HAL tej magistrali, nigdy muteks
ekspandera. Rdzeń 0 może rozpocząć zapis do flash, gdy wał stoi, a VP37
zwolni wyjścia na czas zapisu. Niezerowy PWM dawki lub żądanie otwarcia P7
blokuje nowe zapisy i czeka na zakończenie trwającej operacji. Menedżer DTC
przechowuje w tym czasie zmiany w RAM. Przy gotowej pompie rdzeń 0 może raz
na postój silnika wyłączyć przekaźnik K1 na czas automatycznej próby zapisu
DTC. Po błędzie zmiany nadal czekają na zapis. Rdzeń 0 może go ponowić,
gdy wykryje ruch i kolejny postój albo gdy pompa zwolni wyjścia przy
nieruchomym wale. Zarówno zapis DTC, jak i skasowanie referencji gotowej
pompy wymagają, by rdzeń 1 wstrzymał sterowanie na granicy kroku przy
zerowym żądaniu dawki i zerowym PWM.

Usługi VP37 (odczyty Adjustometera, temperatura paliwa, publikowany stan)
startują, zanim ECU sprawdzi kanały PWM napędu. Rdzeń 0 czeka na informację
z rdzenia 1 o wyniku rejestracji przerwania Halla. Błąd pozostawia pompę
zatrzymaną i powoduje U190C. Brak kanału PWM zgłasza swój DTC
i trzyma napęd zatrzymany, a Adjustometer jest dalej odczytywany i jego
temperatura paliwa trafia do CAN i OBD.

Rdzeń 1 odczytuje rejestry Adjustometera `0x05..0x34` w jednej transakcji I2C
obejmującej 48 bajtów. Szybka ramka dostarcza wszystkie pola sterowania,
a opcjonalna diagnostyka temperaturę układu i flagi poprawności. Rdzeń 0
drukuje te zapisane wartości bez dostępu do magistrali sprzężenia. Strumień
metryk zostawia w kolejce TX miejsce na kolejną partię odpowiedzi na komendy.

Główne sterowniki VP37, turbo, RPM, wentylatora, grzałki, świec, szyb i stanu
silnika znajdują się w `ecu_context_t` w [ecuContext.h](../ecuContext.h).
CAN, czujniki, DTC, czas RTC, OBD i sesja konfiguratora mają stan lokalny w plikach.

## Obroty silnika

Wejście wału dostarcza 32 równomiernie rozmieszczone zbocza narastające na
obrót. ISR zapisuje znaczniki czasu w mikrosekundach. Odrzuca okresy krótsze
niż 94 µs (granica pomiaru 20000 rpm), nie przesuwając ostatniego przyjętego
zbocza. Ta granica jest oddzielna od progu ochrony silnika 5000 rpm.

Na rdzeniu 1 `RPM_process()` na krótko maskuje lokalne przerwania, aby
skopiować dziewięć znaczników czasu. Oblicza RPM z ostatnich od jednego do
ośmiu okresów mieszczących się w 25 ms. Gdy pojedynczy okres jest dłuższy,
używa go samodzielnie. Pierwsze zbocze rozpoczyna pomiar, a drugie daje
wynik. Rdzeń 0 odczytuje tę uśrednioną prędkość atomowo na potrzeby
telemetrii.

Ochrona VP37 korzysta bezpośrednio z okresów przyjętych przez przerwanie.
Przy 32 zboczach na obrót okres 375 µs odpowiada dokładnie 5000 obr./min.
Cztery kolejne krótsze przyjęte okresy (`RPM_OVERSPEED_CONFIRM_PERIODS`
w `config.h`) blokują napęd, nawet przed pierwszym wywołaniem
`RPM_process()`. Przy 5000 obr./min trwają razem 1,5 ms, mniej niż jeden
5-milisekundowy krok sterowania. Pojedyncze zakłócenie dzieli jeden okres
najwyżej na dwa krótkie, a spóźniona obsługa przerwania Halla skraca tylko
następny okres, więc nawet oba zdarzenia razem nie wyłączają napędu.
Odrzucone zbocze ani nie przedłuża, ani nie przerywa serii, a pomiar
wznowiony po utracie sygnału liczy ją od zera. Kolejny przyjęty okres
odpowiadający prędkości najwyżej 5000 obr./min lub 20 ms bez następnego
przyjętego zbocza kończy stan przekroczenia. Przerwanie zapamiętuje również krótkie
przekroczenia, aby rdzeń 0 mógł zgłosić P0219. Ten sam warunek obowiązuje
przy otwieraniu zaworu oraz w pętli sterowania. Na końcu wymuszonej
kalibracji ECU wymaga dodatkowo 500 ms bez zbocza Halla przed ponownym
otwarciem zaworu. Nawet zbocze odrzucone przy pomiarze prędkości rozpoczyna
odliczanie od nowa.

Sygnał wygasa po trzykrotności ostatniego przyjętego okresu, ograniczonej do
20-500 ms. Po pierwszym zboczu jest 500 ms na odebranie drugiego. Wygaśnięcie
zeruje wynik i odrzuca historię; ponowny pomiar wymaga dwóch nowych zboczy.
Różnice czasu obsługują zawinięcie 32-bitowego licznika mikrosekund.
To pomiar prędkości na równomiernym kole, bez dekodowania fazy wału lub
brakujących zębów.

## Budżet RAM sterowania

ECU zachowuje prąd i napięcie w pierścieniu dwóch kanałów; multiplekser
czujników pozostaje częścią skanu DMA z trzema kanałami. Redukcja prądu
oraz śledzenie zboczy używają `HAL_RAM_FUNC`, ograniczając pobieranie kodu
z flash. Pozostały kod VP37 działa z flasha na obu targetach. Całe jednostki
VP37 w SRAM (`HAL_RAM_CODE_SOURCES`) skracają krok sterowania na RP2350, ale
na stanowisku przesuwały miejsce, w którym nastawnik zatrzymuje się w paśmie
martwym całki przy górze skoku: z jednostkami prądu i sprzężenia w SRAM
ustalał się niżej przy 90,5 %, z samym krokiem w SRAM w połowie postojów
90 % trzymał pozycję nad celem. Build zostawia je więc we flashu; w obrazie
stanowiskowym RP2040 i tak brakuje na nie SRAM. Ślad stanowiskowy mieści 1024 pełne próbki z flagami zapisanymi
jako bity. Długość określa `VP37_TRACE_SAMPLES`. Po zmianie buforów lub kodu
w RAM sprawdź mapy pamięci ELF obu wariantów firmware.

## Mapa źródeł

| Plik | Zadanie |
|---|---|
| [start.c](../start.c) | Kolejność startu, timery, watchdog i pętle rdzeni. |
| [sensors.c](../sensors.c) | Wejścia analogowe, w tym `F_VOLTS` z własnego dzielnika napięcia ECU, filtrowane żądanie kierowcy, PCF8574, odczyty I²C i kanały PWM z polaryzacją pinów dobraną do driverów. |
| [can.c](../can.c) | Główne ramki CAN, w tym publikacja RPM. |
| [obd-2.c](../obd-2.c) | Wejście OBD CAN i odpowiedzi ISO-TP. |
| [obd_j1979.c](../obd_j1979.c) | Usługi SAE J1979 i PID Mode 01. |
| [obd_ford_diag.c](../obd_ford_diag.c) | Ford EEC-V UDS, KWP2000 i SCP. |
| [dtcManager.c](../dtcManager.c) | Zapis i odczyt diagnostyczny DTC. Rejestrowane kody to aliasy z [dtc_codes.h](../dtc_codes.h), a ich opisy pochodzą ze wspólnego katalogu. |
| [ecuPersistence.c](../ecuPersistence.c) | Serializacja operacji flash oraz sprawdzenie ruchu wału i aktywnych wyjść VP37 przed zapisem. |
| [common/obdDefinitions](../../common/obdDefinitions/) | Katalog DTC współdzielony przez moduły: ogólne kody SAE J2012 i kody projektu U19xx z opisami, wyszukiwanie opisu i postać drukowana (`P0116`). Listę [obdDefinitions_sources.txt](../../common/obdDefinitions/obdDefinitions_sources.txt) buildy czytają tak jak listę VP37 niżej. |
| [rpm.c](../rpm.c) | Przechwytywanie zboczy Halla, uśrednione obroty i wykrywanie przekroczenia prędkości dla napędu VP37 i P0219. |
| [common/vp37](../../common/vp37/) | Sterownik współdzielony przez ECU i VP37TestBench. Listę [vp37_sources.txt](../../common/vp37/vp37_sources.txt) czyta CMake testów, a generator VS Code wpisuje ją do manifestów modułów z `sharedSources`. |
| [vp37.c](../../common/vp37/vp37.c) | Start pompy, API żądania i cykl sterowania. |
| [vp37_adapter.c](../vp37_adapter.c) | PWM ECU, zawór stop na P7 PCF8574, ochrona przed nadobrotami, I²C Adjustometera, sprawdzanie P7 podczas kalibracji, wstrzymanie sterowania na czas skasowania referencji, odczyty Adjustometera między próbami kalibracji, wartość `F_FUEL_TEMP` ze stanu publikowanego, ważność temperatury paliwa dla CAN i OBD, U190A po trwałej awarii czujnika paliwa oraz P0560/P0563/U190B po trwałym błędzie zasilania. |
| [vp37_adjustometer.c](../../common/vp37/vp37_adjustometer.c) | Ramki, diagnostyka i oczekiwanie na poziom odniesienia. |
| [vp37_snapshot.c](../../common/vp37/vp37_snapshot.c) | Publikowanie i kopiowanie stanu bez blokady. |
| [vp37_feedback.c](../../common/vp37/vp37_feedback.c) | Położenie ze znakiem, kalibracja skoku i zapisana referencja kalibracji. |
| [vp37_compensation.c](../../common/vp37/vp37_compensation.c) | Napięcie, temperatura paliwa i rezystancja cewki. |
| [vp37_control.c](../../common/vp37/vp37_control.c) | Mapa podtrzymania, wyuczona korekta, PID, martwa strefa i postój. |
| [vp37_current.c](../../common/vp37/vp37_current.c) | Pomiar prądu na boczniku. |
| [vp37_current_control.c](../../common/vp37/vp37_current_control.c) | Sprzężenie ON i historia PWM. |
| [vp37_tuning.c](../../common/vp37/vp37_tuning.c) | Sprawdzane zakresy nastaw stanowiska. |
| [vp37_telemetry.c](../../common/vp37/vp37_telemetry.c) | Próbki sterowania i ślady na rdzeniu 0, tylko obraz stanowiskowy. |
| [turbo.c](../turbo.c), [engineMaps.c](../engineMaps.c) | Sterowanie doładowaniem i tabela N75. |
| [vp37_maps.c](../../common/vp37/vp37_maps.c) | Mapa podtrzymania i zmiany całki oraz martwej strefy. |
| [engineFan.c](../engineFan.c), [engineHeater.c](../engineHeater.c), [glowPlugs.c](../glowPlugs.c), [heatedWindshield.c](../heatedWindshield.c) | Wyjścia przekaźnikowe. |
| [engineFuel.c](../engineFuel.c) | Poziom paliwa. |
| [rtcTime.c](../rtcTime.c) | Czas UTC z ramki `0x130` Fiesta_clock. Oznacza pierwsze wystąpienie DTC i raport restartu przez watchdog; po 3 s bez zaufanej ramki czas jest nieznany. |
| [config.c](../config.c) | Ustawienia i sesja konfiguratora. |
| [tests.c](../tests.c) | Rejestr testów, sterowane elementy, dostępność sekwencji i konfiguratora. |
| [tests_workers.c](../tests_workers.c) | Generatory żądań, czynności jednorazowe i postęp. |
| [tests_helpers.c](../tests_helpers.c) | Parametry ECU, komendy VP37, zadawanie demand i blokada RPM dla [wspólnego runnera (EN)](../../common/test_runner/README.md); bezczynne funkcje bez `ECU_FUNCTIONAL_TESTS_ENABLED`. |
