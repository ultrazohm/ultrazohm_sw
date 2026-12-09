# TODO – Prüfstand Wolfspeed / Siemens 1C4164B (+ 1LA7073 Niedervolt)

Stand 09.12.2026. Hintergrund und Messwerte stehen in [README.md](README.md).

## A. Encoder / Drehzahl / Winkel

- [ ] **PLL-Sprung beim ersten Indeximpuls abfangen.** Der IP setzt die Position beim ersten Index auf 0. Die PLL schwingt dann etwa 20 ms durch, im Log 1LA7073 vom 09.12. bis −560 rpm. Möglichkeiten: PLL-Winkel bei steigender Flanke von `index_found` nachführen (braucht eine Set- oder Reset-Funktion in `uz_pos_to_speed_pll`) oder `im_speed_pll_rpm` bis zum ersten Index ausblenden.
- [ ] **Drehzahlrückführung für die Regelung festlegen:** `im_speed_rpm` (IP) oder `im_speed_pll_rpm`. Am besten umschaltbar machen (Define oder JavaScope-Button).
  - 1C4164B (1024 Striche): Die PLL ist deutlich ruhiger (σ 0,7 statt 3,8 rpm).
  - 1LA7073 (5000 Striche): Beide sind praktisch gleich gut.
- [ ] **PLL-Bandbreite je Maschine:** `MOTOR_Speed_PLL_natural_frequency_Hz` in den Maschinenblock verschieben. Beim 1024-Strich-Geber waren 20 Hz deutlich ruhiger als der Default von 50 Hz.
- [ ] **1C4164B: 0,23 % Drehzahlabweichung** zwischen IP und Position klären. Dazu `ip_core_frequency_Hz = 100 MHz` gegen den echten PL-Takt in `xparameters.h` prüfen. Bei der 1LA7073 tritt die Abweichung nach der Strichzahlkorrektur nicht mehr auf, die IP-Drehzahl passt dort.
- [ ] **1C4164B: Position 2…4096** (die Werte 0 und 1 fehlen) beim Überlauf bzw. Offset von `position_wOffset` prüfen.
- [ ] **1C4164B: Welligkeit der Ordnung 26 im Gebersignal:** Kupplung und Geberanbau mechanisch prüfen.
- [ ] **Project Wizard:** `d5_adapter_init.c` verwendet jetzt `MOTOR_ENCODER_LINES_PER_MECHANICAL_TURN`. Ein neuer Wizard-Export schreibt wieder `1024U` hinein. Entweder die Strichzahl in der Wizard-Konfiguration pflegen oder nach dem Export nachziehen.
- [ ] Winkel ist erst nach dem ersten Indeximpuls absolut. Für die IM-FOC (Beobachterwinkel) ist das unkritisch, für die Diagnose `flux_rotor_angle_difference_rad` gilt es zu beachten.

## B. Schutz und Diagnose

- [ ] **Phasenstrom-Summe immer berechnen.** `phase_current_sum_A/_violation` wird in U/f nur mit aktivem U/f-Beobachter berechnet (in `update_observers()`). Die Berechnung aus dem Beobachterpfad herausziehen und als Schutz verwenden.
- [x] Override `MOTOR_U_F_USE_FIXED_V_DC` entfernt.
- [ ] Nach jeder Änderung am JavaScope-Enum die Nummern in `javascope/properties.ini` nachziehen. Der GUI liest die Namen aus `javascope.h`, die Vorauswahl aber über Indizes.

## C. Aufräumen

- [ ] Commit `32378f826` („testbench changes, needs to be cleaned“) durchsehen: Änderungen in `uz_im_control.c/.h`, `ipc_ARM.c`, FreeRTOS-CAN, `APU_RPU_shared.h`.
- [ ] Commit `40b7a4790` („add fake speed for observer calcs, not working well“): prüfen, ob in `IM_testbench.c` und `ipc_ARM.c` noch Reste der Fake-Drehzahl stecken.
- [ ] Debugkanäle aufräumen, die nur zur Inbetriebnahme dienen: Duty-Summe sowie Hioki U4–U6 / CAN, falls sie nicht mehr gebraucht werden.
- [ ] Kommentar im 1C4164B-Block von `motor_config.h` mit dem Typenschild abgleichen. Dort steht „delta-connected at 230 V“, gerechnet wird aber mit 8 V/Hz (400 V / 50 Hz).

## D. Inbetriebnahme 1LA7073 (60 V, bis 7 Hz)

Auswahl in `testbenchsetup.h` auf `MOTOR_CONFIG_SIEMENS_1LA7073` stellen. `MOTOR_1LA7073_LOW_VOLTAGE_BENCH` ist 1. Nach dem Test wieder auf 1C4164B zurückstellen.

- [x] U/f 4 Hz und 7 Hz: Drehzahl, Winkelrichtung und Ströme plausibel (Log `Log_2026-12-09_14-29-07`).
- [ ] U/f-Beobachter einschalten und den Beobachterfluss gegen Ψ ≈ 0,34 Vs prüfen.
- [ ] FOC-Stromregelung: Verstärkungen mit `calc_pi_gains.py`, Sprungantworten i_d/i_q.
- [ ] Drehzahlregelung im Bereich ≤ 200 rpm (Spannungsgrenze bei 60 V beachten).

## E. Inbetriebnahme 1C4164B (≈ 565 V)

- [x] U/f 2 Hz und 5 Hz im Leerlauf (Log `2611_2-5hz_uf`).
- [ ] Neue Firmware (D5_2-Winkel, PLL) im Leerlauf verifizieren: Winkel-Sägezahn, PLL gegen IP, ISR-Laufzeit.
- [ ] U/f-Hochlauf in Stufen bis 50 Hz. Strom, U_dc und Temperatur beobachten.
- [ ] U/f-Beobachter aktivieren, Fluss gegen Ψ_rated = 1 Vs prüfen.
- [ ] FOC-Stromregelung, danach Drehzahlregler (Kp 0,001 / Ki 0,05 als Start).
- [ ] Lastbetrieb. Ältere Fehlerbilder aus den Parquet-Logs prüfen, ob sie noch auftreten: numerische Instabilität bei 8 Hz, Überstrom bei 35 A, Zwischenkreisüberschlag.
