---
title: "P16: BVH Ray Tracer"
doc_type: Projektni izvještaj
milestone: Checkpoint 5
subject: Paralelni računarski sistemi
mentor: dr. Tarik Hrnjić
authors:
  - { name: Dino Burić, id: 2502/2026 }
  - { name: Ali Fazlić, id: 2590/2026 }
  - { name: Zijad Doglod, id: 2576/2026 }
  - { name: Ajdin Dželo, id: 2527/19540 }
date: Sarajevo, decembar 2026.
footer: "P16: BVH Ray Tracer  |  Checkpoint 5"

abstract: |
  U ovom checkpointu odgovaramo na dva pitanja: zašto efikasnost paralelne verzije
  opada s brojem niti i koliko SIMD ubrzava skalarnu verziju. Efikasnost opada iz
  dva razloga. Kod rasporeda `static` uzrok je neravnomjerna raspodjela posla: redovi
  slike traju od 1 ms do 82 ms, pa niti koje dobiju pozadinu čekaju one koje dobiju pod
  i staklo, i do 57 % vremena. Kod rasporeda `dynamic,1` čekanja skoro nema (do 1 %),
  a pad efikasnosti dolazi od hardvera: sporijih efikasnih jezgri (Apple M5),
  hyper-threadinga (Intel), nižeg takta kad rade sve jezgre i dijeljenog keša, uz mali
  trošak dinamičkog raspoređivanja. Novi BVH sa 4 djeteta po čvoru (BVH4) i AVX2
  testom 4 kutije odjednom ubrzava renderovanje oko 1,5× u odnosu na skalarni binarni
  BVH (1,38–1,65× zavisno od broja niti), od čega sam SIMD daje 1,15–1,21×. Pored
  toga smo napravili ručnu paralelizaciju sa `std::thread` i pokazali da je OpenMP
  jednako brz, pa je zadržan samo OpenMP; popravili smo OpenMP verziju interaktivnog
  pregleda i izmjerili 13 OpenMP rasporeda. Sve paralelne i SIMD slike su bit po bit
  iste kao sekvencijalna.

references:
  - "Wald, I., Woop, S., Benthin, C., Johnson, G. S., Ernst, M. (2014). Embree: A Kernel Framework for Efficient CPU Ray Tracing. ACM Transactions on Graphics, 33(4)."
  - "Amdahl, G. M. (1967). Validity of the single processor approach to achieving large scale computing capabilities. AFIPS Spring Joint Computer Conference."
  - "OpenMP Architecture Review Board. OpenMP Application Programming Interface, verzija 5.1 (2020). openmp.org/specifications."
  - "Howard Oakley (2025). Updated CPU core frequencies for all current Apple silicon Macs. eclecticlight.co/2025/10/30/updated-cpu-core-frequencies-for-all-current-apple-silicon-macs."
  - "Intel Corporation. Intel Core i5-1135G7 Processor, specifikacije. intel.com/content/www/us/en/products/sku/208922."
  - "Advanced Micro Devices, Inc. AMD Ryzen AI 9 HX 370, specifikacije. amd.com/en/products/processors/laptop/ryzen/ai-300-series/amd-ryzen-ai-9-hx-370.html."
  - "AnandTech (2024). The AMD Ryzen AI HX 370 Review. anandtech.com/show/21485/the-amd-ryzen-ai-hx-370-review."
  - "Intel Corporation. Intel Intrinsics Guide (AVX2). intel.com/content/www/us/en/docs/intrinsics-guide."
---

# Pitanja na koja odgovaramo

Nakon Checkpointa 4 dobili smo dva pitanja. Kratki odgovori su ovdje, a mjerenja na
kojima se zasnivaju u sekcijama 2 do 4.

## Zašto efikasnost opada kad se doda više niti?

Efikasnost je ubrzanje podijeljeno brojem niti, E = S / p. Na oba računara na kojima
smo mjerili skaliranje ona opada: na Apple M5 sa 76 % (4 niti) na 53 % (10 niti),
a na Intel i5-1135G7 sa 63 % (4 niti) na 45 % (8 niti), raspored `dynamic,1`. Razlog
zavisi od rasporeda (sekcija 3):

1. **Raspored `static`: neravnomjerna raspodjela posla.** Funkcija
   `camera::render_row` za svaki piksel reda ispaljuje zrake (`get_ray`) i prati ih kroz
   scenu (`ray_color`). Zraka koja pogodi crnu pozadinu završi odmah, a zraka koja pogodi
   pod od kutija, staklo ili maglu se odbija i do 20 puta. Zato redovi traju vrlo
   različito: od 1,1 do 82 ms (sekvencijalno, Apple M5). `static` svakoj
   niti unaprijed da jednak broj uzastopnih redova, pa nit koja dobije pozadinu završi za
   djelić sekunde i čeka nit koja dobije pod. S 10 niti one ukupno provedu 56 %
   vremena u čekanju na kraju petlje, a efikasnost je samo 31 %. Ovu hipotezu smo
   potvrdili mjerenjem vremena svake niti (sekcija 3.1).
2. **Raspored `dynamic,1`: uglavnom hardver.** Nit uzima sljedeći red tek kad završi
   prethodni, pa sve niti završe skoro istovremeno: čekanje je samo do 1,3 %
   vremena. Efikasnost ipak opada, jer **svaki red traje duže kad radi više niti**: zbroj
   vremena rada svih niti je 1,82 puta veći od sekvencijalnog vremena s 10 niti.
   Uzroci su u procesoru:
   - Apple M5 ima 4 brze performansne (P) i 6 sporijih efikasnih (E) jezgri. Niti 5 do
     10 rade na E jezgrima, koja ovdje rade oko 0,4 posla P jezgra.
   - Intel i5-1135G7 ima 4 jezgre s hyper-threadingom: niti 5 do 8 dijele jezgru s
     drugom niti, pa od 4 do 8 niti ubrzanje raste samo 1,43×.
   - Kad rade sve jezgre, takt po jezgri je niži nego kad radi jedna (turbo), a jezgre
     dijele keš i memorijsku propusnost.
   - AMD Ryzen AI 9 HX 370 ima isti problem kao M5: 4 brze jezgre Zen 5 (do 5,1 GHz)
     i 8 manjih Zen 5c (do 3,3 GHz, s manje L3 keša), uz hyper-threading.
3. **Trošak dinamičkog raspoređivanja.** Kod `dynamic` nit za svaki red mora od
   OpenMP-a uzeti sljedeći broj iz zajedničkog brojača, a `static` podjelu izračuna
   jednom. Taj trošak je mali, ali mjerljiv: OpenMP s jednom niti je 0,8 % sporiji
   od sekvencijalne petlje, a `static,1` (kružna podjela po jedan red, bez brojača) je
   brži od `dynamic,1` za 1,5–8 % na Apple M5 i 1,8 % na i5-1135G7 (sekcija 3.4).

## Koje je ubrzanje SIMD verzije u odnosu na skalarnu?

**Oko 1,5×.** Na Intel i5-1135G7 BVH sa 4 djeteta po čvoru i AVX2 testom 4 kutije
odjednom (`--bvh bvh4-simd`) renderuje finalnu scenu 1,47× brže od skalarnog binarnog
BVH-a sekvencijalno, 1,65× brže s jednom OpenMP niti i 1,38× brže s 8 niti (sekcija 4).
Od toga nova struktura stabla daje 1,17–1,37×, a sam SIMD na istom stablu još
1,15–1,21×. Slika je u sva tri slučaja bit po bit ista. Raniji SIMD iz Checkpointa 4
(jedna zraka protiv jedne kutije) bio je 7–11 % sporiji od skalarnog, pa je uklonjen.

# Računari i uslovi mjerenja

Mjerimo vrijeme renderovanja finalne scene (scena 10, slika 1), bez izgradnje scene i
BVH-a, kao medijan ponavljanja. Svaki red ima svoje sjeme slučajnih brojeva, pa svaka
ispravna paralelna verzija daje bit po bit istu sliku kao sekvencijalna; skripte to
provjeravaju za svako mjerenje (kolona `image_check`). Ako nije drugačije navedeno,
slika je 400×400, 100 uzoraka po pikselu, dubina 20.

![Finalna scena (scena 10), 400×400, 1000 uzoraka po pikselu, dubina 20. Gornja trećina slike je uglavnom crna pozadina (uz svjetlo), a donja polovina pod od kutija, staklo, metal i magla.](finalna_scena.png){width=8cm}

| Računar | Jezgre / niti | Takt (najviše) | SIMD | Kompajler |
|---|---|---|---|---|
| Apple M5 | 4 P + 6 E / 10 | P 4,61 GHz, E 3,05 GHz | NEON | Apple clang 21, libomp |
| AMD Ryzen AI 9 HX 370 | 4 Zen 5 + 8 Zen 5c / 24 | 5,1 GHz / 3,3 GHz | AVX2, AVX-512 | — |
| Intel Core i5-1135G7 | 4 / 8 (hyper-threading) | 4,2 GHz | AVX2, AVX-512 | MSVC 19.51, OpenMP 2.0 |
| Intel Core i5-7200U | 2 / 4 (hyper-threading) | 3,1 GHz | AVX2 | Clang 23.1.7 |

: Računari tima. Taktovi su iz specifikacija proizvođača i mjerenja [4–7].

Skaliranje i rasporede smo mjerili na Apple M5 i Intel i5-1135G7, oba na punjaču, u
režimu visokih performansi i bez drugih programa. Prvo mjerenje na M5 smo odbacili i
ponovili: u pozadini je radio program koji je zauzimao više od jednog jezgra, pa je
sekvencijalno vrijeme bilo 13–14 s umjesto 11,4 s. Na sličan način je na Intel računaru
odbačeno mjerenje tokom kojeg se pokrenuo Windows Update. Na Intel računaru smo
primijetili i zagrijavanje: vremena iste
kombinacije rastu tokom mjerenja. Skripte za rasporede zato mjere u krugovima: svaki
krug izmjeri sve rasporede jednom i počne od drugog rasporeda, pa zagrijavanje podjednako
pogađa sve.

# Zašto efikasnost opada s brojem niti

## Neravnomjerna raspodjela posla kod rasporeda `static`

Napravili smo mali mjerni program koji koristi kod projekta (`camera::render_row` i
finalnu scenu). On prvo sekvencijalno izmjeri vrijeme svakog reda, a zatim renderuje
sliku s OpenMP-om i za svaku nit zapiše koliko je vremena radila i kada je završila.
Razlika između trajanja paralelne petlje i rada niti je vrijeme koje je nit provela
čekajući ostale na implicitnoj barijeri na kraju petlje.

![Vrijeme renderovanja svakog reda finalne scene, sekvencijalno, Apple M5, 100 spp, dubina 20 (CSV: `Apple-M5_row-times_20261214-124000.csv`).](vrijeme_po_redu.png){width=15cm}

Vrijeme reda zavisi od toga šta zrake tog reda pogode (slika 2). Gornjih 120 redova je
skoro samo crna pozadina (1,2–3,5 ms po redu), a redovi u donjoj trećini, gdje su pod
od kutija, staklene sfere i magla, traju 61–75 ms. Najsporiji red je 78
puta sporiji od najbržeg, a koeficijent varijacije vremena redova je 83 %.

`static` bez veličine komada dijeli 400 redova na p uzastopnih blokova jednake veličine.
Blokovi zato nose vrlo različit posao:

| Niti | `static`: vrijeme | efikasnost | čekanje | prva nit gotova | `dynamic,1`: vrijeme | efikasnost | čekanje |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 4 | 5,94 s | 51 % | 42,9 % | 0,13 s | 4,14 s | 73 % | 0,4 % |
| 8 | 4,29 s | 35 % | 54,3 % | 0,08 s | 2,49 s | 61 % | 0,7 % |
| 10 | 3,93 s | 31 % | 56,5 % | 0,07 s | 2,23 s | 54 % | 1,3 % |

: Rad i čekanje niti, Apple M5, 400×400, 100 spp, dubina 20. "Čekanje" je udio ukupnog vremena niti proveden na barijeri na kraju petlje (`Apple-M5_load-balance_20261214-124000.txt`).

![Vrijeme rada (plavo) i čekanja (sivo) svake od 10 niti na Apple M5. Lijevo `static`: prve tri niti dobiju pozadinu i skoro cijelo vrijeme čekaju. Desno `dynamic,1`: sve niti rade do kraja.](rad_i_cekanje_po_niti.png){width=15cm}

Kod `static` prva nit dobije pozadinu i završi za oko 0,1 s, a zatim čeka. Ista pojava se
vidi i na Intel i5-1135G7: ručna `std::thread` verzija s opcijom `--stats` pokazala je da
je prva nit završila nakon samo 3 % ukupnog vremena, a `static` je s 8 niti dao ubrzanje
2,76× naspram 4,00× za `dynamic,1` (tabela 9). Rasporedi s malim komadima (`static,1`,
`dynamic,1`, `guided,1`) problem rješavaju: skupi i jeftini redovi se izmiješaju među
nitima, pa sve niti završe skoro istovremeno (čekanje 0,4–1,3 %). Hipoteza je time
potvrđena: kod `static` je glavni uzrok niske efikasnosti raspodjela posla, a ne hardver.

## Ograničenja hardvera kod rasporeda `dynamic,1`

Ako bi niti radile jednako brzo kao jedna nit, zbroj vremena rada svih niti bio bi
jednak sekvencijalnom vremenu. Mjerenje pokazuje da nije: isti posao (400 redova) s više
niti traje ukupno duže.

| Niti | Vrijeme | Efikasnost | Čekanje na kraju | Zbroj rada niti / sekvencijalno |
|---:|---:|---:|---:|---:|
| 1 (sekvencijalno) | 12,11 s | 100 % | — | 1,00 |
| 4 | 4,14 s | 73 % | 0,4 % | 1,36 |
| 8 | 2,49 s | 61 % | 0,7 % | 1,64 |
| 10 | 2,23 s | 54 % | 1,3 % | 1,82 |

: Raspored `dynamic,1` na Apple M5: čekanja skoro nema, ali svaki red traje duže.

Efikasnost se gotovo tačno poklapa s recipročnom vrijednošću zadnje kolone (npr.
1 / 1,82 = 0,55). Gubitak, dakle, nije u čekanju nego u tome što svaka nit
radi sporije. Uzroci su u procesoru.

**Brze i spore jezgre (Apple M5).** M5 ima 4 performansne jezgre (do 4,61 GHz) i 6
efikasnih (do 3,05 GHz), koje su i arhitektonski jednostavnije [4]. Do 4 niti operativni
sistem koristi P jezgre, a niti 5 do 10 idu na E jezgre. Iz tabele 4 (sekcija 3.3) se
vidi koliko one doprinose: prelaz s 4 na 8 niti dodaje 1,67 ubrzanja, tj. oko
0,42 po E jezgri, a prelaz s 8 na 10 niti još manje (0,30 po jezgri). Formula za
efikasnost pretpostavlja 10 jednakih jezgri. Ako bi 4 P jezgre skalirale savršeno, a
svaka E jezgra dala 0,4 posla P jezgre, najveće moguće ubrzanje bi bilo oko
4 + 6 · 0,4 = 6,4×, a ne 10×. Izmjereno ubrzanje s 10 niti (5,31×) je oko 83 % tog
maksimuma; ostatak gubitka je takt i dijeljeni keš (ispod).

**Hyper-threading (Intel).** i5-1135G7 ima 4 fizičke jezgre i 8 logičkih niti. Dvije
niti na istoj jezgri dijele njene računske jedinice i keš, pa druga nit tipično donese
20–30 % više posla, a ne 100 %. Izmjereno: od 4 do 8 niti ubrzanje raste sa 2,51× na
3,59× (1,43×) u `raytracer`-u i sa 3,00× na 3,45× (1,15×) u `interactive`-u. Efikasnost
u odnosu na fizičke jezgre je 3,59 / 4 ≈ 90 %. Isto važi za i5-7200U (2 jezgre / 4 niti)
i Ryzen AI 9 HX 370 (12 jezgri / 24 niti).

**Takt i dijeljeni resursi.** Efikasnost pada već s 2 i 4 niti, iako su to sve P jezgre,
odnosno fizičke jezgre na Intelu: na M5 je s 4 niti 76 %, na i5-1135G7 63 %. Kad radi
samo jedna jezgra, procesor joj daje najveći takt (i5-1135G7 do 4,2 GHz [5]); kad rade
sve, takt po jezgri je niži zbog ograničenja snage i temperature laptopa. Sekvencijalna
osnova zato radi na "bržoj" jezgri od paralelne verzije. Jezgre dijele i keš (L2 po
klasteru na M5, L3 na Intelu) i memorijsku propusnost, a obilazak BVH-a čita memoriju
"na preskok". Taktove nismo mjerili (za to treba administratorski pristup, npr.
`powermetrics`), pa je ovaj dio zaključak iz rezultata.

**Ryzen AI 9 HX 370.** Ovaj procesor ima dva klastera: 4 jezgre Zen 5 do 5,1 GHz i 8
jezgri Zen 5c do 3,3 GHz [6]. Zen 5c ima iste izvršne jedinice, ali niži takt i pristup
samo 8 MB L3 keša od ukupnih 24 MB [7]. Uz to svaka jezgra ima dvije niti
(hyper-threading). To je isti problem kao na M5, samo izraženiji: od 24 niti samo 4 rade
na najbržim jezgrama. Na ovom računaru skaliranje još nismo izmjerili, pa je ovo
očekivanje, a ne rezultat.

**Šta nije razlog.** Sekvencijalni dio programa (Amdahlov zakon [2]) ovdje skoro ne
utiče: izgradnja scene i BVH-a nije uključena u mjereno vrijeme, a petlja po redovima je
cijeli posao. *False sharing* smo provjerili: niti pišu cijele redove (red je 9600 B,
oko 150 linija keša), generator slučajnih brojeva je `thread_local`, a `hit_record` od
Checkpointa 4 sadrži običan pokazivač na materijal umjesto `shared_ptr` (koji bi pri
svakom pogotku mijenjao zajednički atomski brojač).

## Mjerenje skaliranja

| Niti | Apple M5: vrijeme | Ubrzanje | Efikasnost | i5-1135G7: vrijeme | Ubrzanje | Efikasnost |
|---:|---:|---:|---:|---:|---:|---:|
| seq | 11,38 s | 1,00× | — | 30,92 s | 1,00× | — |
| 1 | 11,48 s | 0,99× | 99 % | 30,89 s | 1,00× | 100 % |
| 2 | 6,21 s | 1,83× | 92 % | 17,57 s | 1,76× | 88 % |
| 4 | 3,73 s | 3,05× | 76 % | 12,30 s | 2,51× | 63 % |
| 8 | 2,41 s | 4,72× | 59 % | 8,62 s | 3,59× | 45 % |
| 10 | 2,14 s | 5,31× | 53 % | — | — | — |

: Skaliranje `raytracer`-a, raspored `dynamic,1`, 3 ponavljanja (CSV: `Apple-M5_binary_20261214-123643.csv`, `…i5-1135G7…_scalar_20261212-220007.csv`).

Interaktivni pregled (`interactive --no-window`, do 50 uzoraka, dubina 10) skalira
slabije, jer se paralelna petlja pokreće za svaki od 50 prolaza i nakon svakog prolaza
glavna nit računa prikazanu sliku: na i5-1135G7 1,85× s 2 niti, 3,00× s 4 i 3,45× s 8
niti (efikasnost 43 %), a na Apple M5 1,77×, 2,46×, 3,60× i 3,96× s 10 niti (efikasnost
40 %; CSV: `Apple-M5_scalar_interactive_20261214-124243.csv`).

## Trošak dinamičkog raspoređivanja

Kod `dynamic,c` nit nakon svakog komada od c redova poziva OpenMP da dobije sljedeći
komad iz zajedničkog brojača, što je atomska operacija nad memorijom koju dijele sve
niti. `static,c` dijeli komade kružno (nit k dobije komade k, k + p, k + 2p, ...) i to
izračuna jednom, bez komunikacije. Kad je komad jedan red (oko 28 ms posla na M5), taj
trošak je mali u odnosu na posao:

- OpenMP s jednom niti i `dynamic,1` je 0,8 % sporiji od sekvencijalne petlje na M5,
  a 0,1 % na i5-1135G7.
- `static,1` je na i5-1135G7 1,8 % brži od `dynamic,1` (3,19 s naspram 3,24 s, 8 niti).
  Na M5 je `static,1` 1,5 % brži pri 100 spp i dubini 20, a 8 % brži pri 50 spp i
  dubini 10 (0,90 s naspram 0,98 s, 10 niti), gdje su redovi kraći pa se trošak po redu
  više vidi.
- U `interactive`-u je trošak veći, jer se petlja pokreće za svaki prolaz od jednog
  uzorka po pikselu (50 puta za 50 uzoraka), pa se i čekanje na barijeri na kraju
  prolaza ponavlja 50 puta.

Dinamičko raspoređivanje se, dakle, plaća sa 1–2 % kod dugih redova, a do 8 % kod
kratkih, ali uklanja čekanje od 43–57 % koje ima `static`. `static,1` ovdje radi jednako
dobro bez tog troška, jer kružna podjela po jedan red sama izmiješa skupe i jeftine
redove; `dynamic,1` je sigurniji kad se ne zna kako je posao raspoređen po slici.

# SIMD: BVH sa 4 djeteta i AVX2

## Zašto raniji SIMD nije ubrzao program

U Checkpointu 4 test presjeka zrake s kutijom (`aabb::hit_simd`) je u jedan AVX2
registar stavljao ose x, y i z jedne kutije. Registar ima 4 mjesta za `double`, pa je
jedno bilo prazno, a pakovanje podataka (`_mm256_set_pd`), provjere posebnih slučajeva i
horizontalni minimum i maksimum na kraju koštali su više nego što je paralelni račun
uštedio. Skalarni test uz to prekida čim jedna osa pokaže promašaj. Na i5-7200U SIMD
verzija je bila 0,89× (51,2 s naspram 57,5 s, scena 10) odnosno 0,93× (821 s naspram
886 s, scena 7) skalarne. Kasnije smo našli i da `CMakeLists.txt` nije imao zastavicu za
AVX2, pa se u podrazumijevanom buildu SIMD kod nije ni prevodio. Po Amdahlovom zakonu
[2] ni beskonačno brz test kutije ne bi dao više od 1 / 0,75 ≈ 1,33×, jer `aabb::hit`
uzima oko 25 % vremena (profil iz Checkpointa 3).

## Jedna zraka protiv 4 kutije

Nova implementacija (`src/bvh4.h`) koristi pristup iz Embree-ja [1]: BVH čvor ima 4
djeteta, a kutije djece su zapisane po osama (*structure of arrays*): `lo[x][0..3]`,
`lo[y][0..3]`, `lo[z][0..3]` i isto za gornje granice. Jedan AVX2 registar tada drži istu
osu sve 4 kutije, učita se jednom instrukcijom i sva 4 mjesta rade koristan posao, bez
pakovanja i bez horizontalne redukcije [8]. Pakete zraka (4 zrake protiv 1 kutije) smo
odbacili: pomažu samo primarnim zrakama, a nakon prvog odbijanja zrake idu u nasumičnim
smjerovima.

- BVH4 se gradi **istim pravilima** kao binarni BVH (sortiranje po najdužoj osi, podjela
  po sredini), a zatim se binarno stablo sabija: čvor uzme svoje 2 djece i, dok ih ima
  manje od 4, zamijeni dijete s najvećom površinom njegovom djecom. Poređenje zato mjeri
  strukturu, a ne bolji algoritam podjele.
- Čvorovi su u jednom nizu (bez `shared_ptr` i virtualnog poziva po čvoru), obilazak koristi
  stek na steku niti, djeca se obilaze od bližeg ka daljem, a kutija koja počinje iza
  najbližeg pogotka se preskače. Stablo se tokom renderovanja samo čita, pa ga niti
  dijele bez sinhronizacije.
- Opcija `--bvh` bira varijantu: `binary` (stari BVH, osnova), `bvh4` (BVH4, 4 kutije
  jedna za drugom, skalarno) i `bvh4-simd` (isto stablo i obilazak, 4 kutije jednom AVX2
  instrukcijom). `binary` → `bvh4` mjeri dobitak od strukture, a `bvh4` → `bvh4-simd`
  dobitak samo od SIMD-a.
- Redoslijed operanada u AVX2 `min`/`max` je izabran tako da daje bit po bit isti rezultat
  kao skalarni test, i za NaN (zraka paralelna sa stranicom kutije). Svih 9 scena daje
  identičnu sliku sa sve tri varijante.
- CMake opcija `ENABLE_AVX2` je uključena na x86-64 (`/arch:AVX2` na MSVC-u, `-mavx2
  -mfma` na GCC/clangu), a isključena na ARM-u.

**Zašto ručno.** MSVC izvještaj o vektorizaciji (`/Qvec-report:2`) nad cijelim projektom
pokazao je da je automatski vektorizovana samo jedna petlja (punjenje permutacija u
`perlin.h`, pri pravljenju scene). Skalarni test 4 kutije kompajler nije sam vektorizovao,
pa je cijeli dobitak `bvh4` → `bvh4-simd` od ručnog AVX2 koda. `#pragma omp simd` MSVC-ov
OpenMP 2.0 ne prihvata (greška C7660).

## Rezultati

| Niti | binary | bvh4 | bvh4-simd | binary → bvh4 | bvh4 → simd | Ukupno |
|---:|---:|---:|---:|---:|---:|---:|
| seq | 29,77 s | 23,43 s | 20,29 s | 1,27× | 1,15× | **1,47×** |
| 1 | 33,10 s | 24,21 s | 20,08 s | 1,37× | 1,21× | **1,65×** |
| 2 | 19,73 s | 15,00 s | 12,41 s | 1,32× | 1,21× | **1,59×** |
| 4 | 13,40 s | 10,26 s | 8,47 s | 1,31× | 1,21× | **1,58×** |
| 8 | 9,28 s | 7,95 s | 6,75 s | 1,17× | 1,18× | **1,38×** |

: Ubrzanje BVH4 i SIMD-a na Intel i5-1135G7, `dynamic,1`, 3 ponavljanja, sve slike identične (CSV: `…_binary_20261213-211628.csv`, `…_bvh4_20261213-212150.csv`, `…_bvh4-simd_20261213-212559.csv`).

SIMD verzija je oko **1,5×** brža od skalarne binarne (1,38–1,65×), a oba dijela
doprinose: struktura 1,17–1,37×, SIMD još 1,15–1,21×. Za razliku od ranijeg `hit_simd`-a,
novi SIMD je stvarno brži od skalarnog koda. Dobitak je najmanji s 8 niti, jer brži kod
po zraci više otkriva ograničenja hyper-threadinga i memorije iz sekcije 3.2. SIMD i
OpenMP se kombinuju: OpenMP dijeli redove među nitima, a SIMD ubrzava posao unutar
svake niti. Ukupno, `bvh4-simd` s 8 niti (6,75 s) je 4,4× brži od sekvencijalnog
binarnog BVH-a (29,77 s).

Na Apple M5 nema AVX2, a NEON verziju nismo napravili, pa smo tu izmjerili samo
strukturu: `bvh4` je 1,13–1,18× brži od binarnog BVH-a (tabela 6).

| Niti | binary | bvh4 | binary → bvh4 |
|---:|---:|---:|---:|
| seq | 11,38 s | 10,08 s | 1,13× |
| 1 | 11,48 s | 10,08 s | 1,14× |
| 4 | 3,73 s | 3,26 s | 1,15× |
| 10 | 2,14 s | 1,81 s | 1,18× |

: Dobitak od strukture BVH4 na Apple M5 (bez SIMD-a), `dynamic,1`, 3 ponavljanja, slike identične (CSV: `Apple-M5_binary_20261214-123643.csv`, `Apple-M5_bvh4_20261214-123835.csv`).

# Ručna paralelizacija sa std::thread i poređenje s OpenMP-om

## Implementacija

Pored OpenMP-a napravili smo ručnu paralelizaciju sa `std::thread` za `raytracer` i
`interactive`. Jedinica posla je red slike ili pločica N×N piksela. Klasa `work_queue`
implementira tri načina podjele, iste kao OpenMP-ov `schedule`:

- `static`: nit k unaprijed dobije neprekinut blok [k·n/T, (k+1)·n/T), bez komunikacije;
  `static,c` dijeli blokove od c jedinica kružno.
- `dynamic,c`: zajednički `std::atomic<int>` brojač, nit uzme sljedećih c jedinica
  (`fetch_add`).
- `guided,c`: kao `dynamic`, ali se uzima ⌈preostalo / T⌉ jedinica, najmanje c
  (`compare_exchange` petlja).

`thread_runner` pravi T niti koje u petlji uzimaju posao, a opcija `--stats` bilježi
koliko je posla svaka nit uradila i kada je ostala bez posla. U `interactive`-u radne
niti renderuju prolaz, a glavna nit opslužuje GLFW prozor i na pomjeranje kamere
zaustavlja niti.

| Raspored | Redovi | Pločice 16×16 | Pločice 32×32 |
|---|---:|---:|---:|
| `static` | 5,07 s (2,54×) | 5,70 s | 6,85 s |
| `static,4` | 3,56 s (3,61×) | 4,16 s | 5,23 s |
| `dynamic,1` | 3,58 s (3,60×) | 4,08 s | 4,57 s |
| `dynamic,16` | 4,39 s (2,93×) | 4,34 s | 6,03 s |
| `guided,1` | 4,13 s (3,12×) | 4,06 s | 4,65 s |
| `guided,4` | 4,19 s (3,07×) | 4,13 s | 4,60 s |

: `std::thread`, i5-1135G7, 8 niti, 400×400, 50 spp, dubina 10, sekvencijalno 12,88 s (CSV: `…_threads-schedules_20261207-013209.csv`).

`static` s jednim blokom po niti je najgori, iz razloga iz sekcije 3.1. Veliki komadi
(`dynamic,16`, pločice 32×32, koje daju samo 169 jedinica za 8 niti) kvare ravnotežu na
kraju. Pločice nisu donijele ništa: po redovima je isto ili brže, pa OpenMP ostaje po
redovima.

## Popravka OpenMP verzije interaktivnog pregleda

Stara OpenMP verzija `interactive`-a pokretala je `#pragma omp parallel for` za svakih
16 redova, da bi glavna nit između blokova osvježila prozor. To je 25 barijera po
prolazu, a na svakoj sve niti čekaju najsporiji red bloka (16 redova na 8 niti su samo 2
reda po niti). Zato je `std::thread` verzija bila 5–8 % brža (`dynamic,1`: 4,84 s naspram
5,10 s; `guided,1`: 4,89 s naspram 5,31 s).

Sada je cijeli prolaz **jedan** `parallel for`. OpenMP nit 0 je glavna nit, pa nakon
svakog svog reda provjeri da li je vrijeme za osvježavanje prozora (najviše `--refresh-hz`
puta u sekundi). Pomjeranje kamere postavi zastavicu, ostale niti preskoče preostale
redove, uradi se reprojekcija i krene novi prolaz. Usput smo našli da MSVC bez varijable
`OMP_SCHEDULE` koristi `static`, koji je s novim dizajnom loš (0,44 s naspram 0,25 s,
200×200, 20 spp), pa `interactive` tada koristi `dynamic,1`.

## OpenMP naspram std::thread

| Program | Raspored | OpenMP | `std::thread` | Presuda |
|---|---|---:|---:|---|
| raytracer | `static` | 4,55 s | 4,75 s | isto (šum) |
| raytracer | `dynamic,1` | 3,51 s | 3,52 s | isto |
| raytracer | `guided,1` | 3,70 s | 3,69 s | isto |
| interactive | `dynamic,1` | 4,25 s | 4,25 s | isto |
| interactive | `guided,1` | 4,29 s | 4,30 s | isto |

: OpenMP i `std::thread` mjereni naizmjenično, i5-1135G7, 8 niti (CSV: `…_omp-vs-threads_20261212-195524.csv` i `…_20261212-184324.csv`, s presudama u `…-verdict…`).

Prednost `std::thread` verzije u `interactive`-u dolazila je od dizajna (bez barijere
svakih 16 redova), a ne od ručnih niti. S istim dizajnom su OpenMP i `std::thread`
jednako brzi, a OpenMP to postiže jednom `#pragma` linijom umjesto oko 200 linija koda.
Zato smo zadržali samo OpenMP, po redovima, a ručnu verziju uklonili; CSV fajlovi su
ostali kao dokaz.

# OpenMP rasporedi

Dvije skripte za rasporede (za `raytracer` i za `interactive`) mjere 13 rasporeda: `static` (jedan blok po niti) i `static`, `dynamic` i `guided` s komadima
1, 4, 8 i 16 redova, u 5 krugova.

| Raspored | raytracer, i5 (8 niti) | interactive, i5 (8 niti) | raytracer, M5 (10 niti) |
|---|---:|---:|---:|
| `static` | 2,76× | 1,91× | 3,12× |
| `static,1` | **4,07×** | 3,34× | **5,22×** |
| `static,4` | 3,83× | 3,23× | 5,09× |
| `static,8` | 3,55× | 2,91× | 4,28× |
| `static,16` | 3,41× | 2,76× | 3,63× |
| `dynamic,1` | 4,00× | **3,46×** | 4,79× |
| `dynamic,4` | 3,83× | 3,32× | 4,53× |
| `dynamic,8` | 3,60× | 3,10× | 4,46× |
| `dynamic,16` | 3,51× | 3,00× | 4,23× |
| `guided,1` | 3,85× | 3,43× | 4,83× |
| `guided,4` | 3,78× | 3,31× | 4,48× |
| `guided,8` | 3,60× | 3,25× | 4,41× |
| `guided,16` | 3,62× | 3,03× | 3,99× |

: Ubrzanje po rasporedu, 400×400, 50 spp, dubina 10 (CSV: `…i5-1135G7…_scalar_schedules_20261212-225803.csv`, `…_scalar_interactive_schedules_20261212-230317.csv`, `Apple-M5_scalar_schedules_20261214-124107.csv`).

Najbolji su mali komadi (`static,1`, `dynamic,1`, `guided,1`), a što je komad veći, to je
sporije, jer na kraju ostaje manje jedinica posla za izjednačavanje niti. Obični `static`
je daleko najgori na oba računara. U `raytracer`-u je najbrži `static,1` (na i5-1135G7
2 %, na M5 8 % ispred `dynamic,1`, vidi sekciju 3.4), a u `interactive`-u `dynamic,1`.
Kao podrazumijevani raspored skripti i `interactive`-a zadržavamo `dynamic,1`, jer ne
zavisi od toga kako je posao raspoređen po slici. `interactive` je
osjetljiviji na veličinu komada, jer je prolaz od jednog uzorka kratak, pa neravnoteža na
kraju svakog od 50 prolaza više košta.

# Ostale izmjene

- **Skripte za mjerenje.** `benchmark.py` je preimenovan u `benchmark_raytracer.py`, a
  `benchmark_interactive.py` je prepisan po istom uzoru (podaci o računaru, medijan,
  ubrzanje u odnosu na `--mode sequential`, provjera broja niti, isti CSV format). Obje
  skripte same postavljaju `OMP_SCHEDULE` (ranije je MSVC tiho mjerio `static`) i primaju
  `--bvh`. `merge_results.py` pravi posebne tabele za `raytracer` i `interactive`.
- **Greške u buildu i skriptama.** Popravljen je `CMakeLists.txt` koji se nakon spajanja
  grana nije mogao konfigurisati (nedostajao `endif()`), pad `merge_results.py` na
  CSV-ovima s drugačijim kolonama, prazne kolone kompajlera na Visual Studio buildu i
  kolona `openmp`, koju je Excel čitao kao formulu.
- **OpenMP na macOS-u.** Apple clang nema OpenMP, a CMake nije sam pronalazio Homebrew
  `libomp`, pa su se buildovi na M5 tiho pravili bez OpenMP-a. `CMakeLists.txt` sada na
  macOS-u sam pronalazi `libomp` (`brew install libomp`).
- **README** je preuređen: pregled urađenog po checkpointima, najvažniji rezultati, build
  i pokretanje za Windows, macOS i Linux, te pokretanje OpenMP i SIMD verzija.

# Zaključak

Efikasnost paralelne verzije opada iz dva razloga. Kod rasporeda `static` glavni uzrok je
neravnomjerna raspodjela posla: redovi slike traju od 1 ms do 82 ms, pa niti s
jeftinim redovima čekaju i do 57 % vremena. Rasporedi s malim komadima (`dynamic,1`,
`static,1`) to čekanje svode na oko 1 %; dinamičko raspoređivanje pri tome košta 1–8 %. Preostali pad
efikasnosti dolazi od procesora: efikasnih jezgri na Apple M5 i Ryzenu, hyper-threadinga
na Intelu, nižeg takta kad rade sve jezgre i dijeljenog keša. U odnosu na realni
kapacitet procesora (4 P + 6 E jezgri, odnosno 4 fizičke jezgre) efikasnost je oko 80–90 %.

BVH sa 4 djeteta i AVX2 testom 4 kutije odjednom ubrzava renderovanje oko 1,5× u odnosu
na skalarni binarni BVH, a s 8 OpenMP niti ukupno 4,4× u odnosu na sekvencijalnu
skalarnu verziju. Ručna paralelizacija sa `std::thread` nije bila brža od OpenMP-a, pa
je zadržan samo OpenMP. Sve paralelne i SIMD verzije daju bit po bit istu sliku kao
sekvencijalna.
