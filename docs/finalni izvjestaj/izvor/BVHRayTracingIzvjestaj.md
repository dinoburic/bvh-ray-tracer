---
title: "P16: BVH Ray Tracer"
doc_type: Projektni izvještaj
milestone: Finalni izvještaj
subject: Paralelni računarski sistemi
mentor: dr. Tarik Hrnjić
authors:
  - { name: Dino Burić, id: 2502/2026 }
  - { name: Ali Fazlić, id: 2590/2026 }
  - { name: Zijad Doglod, id: 2576/2026 }
  - { name: Ajdin Dželo, id: 2527/19540 }
date: Sarajevo, decembar 2026.
footer: "P16: BVH Ray Tracer  |  Finalni izvještaj"
toc: true

abstract: |
  Cilj projekta bio je napraviti ray tracer u C++-u i ubrzati ga na tri načina: BVH
  strukturom, paralelizacijom na više jezgri i SIMD instrukcijama. Kroz pet checkpointa
  prošli smo put od pregleda literature, preko sekvencijalne verzije prema knjizi
  Ray Tracing: The Next Week, profilisanja i interaktivnog pregleda s reprojekcijom, do
  paralelne i vektorizovane verzije. BVH je na finalnoj sceni sam po sebi skratio
  renderovanje oko 38 puta. Najbolja paralelna verzija dijeli redove slike među nitima
  jednom OpenMP petljom s malim komadima posla (`static,1` ili `dynamic,1`) i daje ubrzanje
  5,31× na Apple M5 (10 niti) i 3,59× na Intel i5-1135G7 (8 niti) u odnosu na
  sekvencijalnu verziju. Najbolja vektorizacija je BVH sa 4 djeteta po čvoru (BVH4) i AVX2
  testom jedne zrake protiv 4 kutije odjednom, koja je oko 1,5× brža od skalarnog binarnog
  BVH-a. Zajedno, BVH4 sa SIMD-om i 8 niti renderuje finalnu scenu 4,4× brže od
  sekvencijalne verzije na Intelu, a BVH4 s 10 niti 6,3× brže na Apple M5. Sve paralelne
  i SIMD verzije daju sliku koja je bit po bit ista kao sekvencijalna. U izvještaju ukratko
  opisujemo svaki checkpoint, a detaljnije najbolju paralelnu i najbolju SIMD verziju,
  mjerenja na kojima se zasnivaju i razloge zbog kojih ubrzanje nije linearno.

references:
  - "Shirley, P., Black, T. D., Hollasch, S. Ray Tracing: The Next Week. raytracing.github.io/books/RayTracingTheNextWeek.html."
  - "Shirley, P., Black, T. D., Hollasch, S. Ray Tracing in One Weekend (serijal i kod). github.com/RayTracing/raytracing.github.io."
  - "Waldemarson, G., Doggett, M. (2025). Parallel Axis Split Tasks for Bounding Volume Construction with OpenMP. GRAPP/VISIGRAPP. doi:10.5220/0013317100003912."
  - "Meister, D., Bittner, J. (2018). Parallel Locally-Ordered Clustering for Bounding Volume Hierarchy Construction. IEEE Transactions on Visualization and Computer Graphics."
  - "Nishimura, S. (2021). Grid-induced bounding volume hierarchy for ray tracing dynamic scenes. The Visual Computer. doi:10.1007/s00371-021-02205-3."
  - "Wald, I., Woop, S., Benthin, C., Johnson, G. S., Ernst, M. (2014). Embree: A Kernel Framework for Efficient CPU Ray Tracing. ACM Transactions on Graphics, 33(4)."
  - "Wang, C. i sar. (2022). An Improved Ray Tracing Acceleration Algorithm Based on Bounding Volume Hierarchies. arXiv:2208.10008."
  - "Nehab, D., Sander, P. V., Lawrence, J., Tatarchuk, N., Isidoro, J. R. (2007). Accelerating Real-Time Shading with Reverse Reprojection Caching. Graphics Hardware 2007."
  - "OpenMP Architecture Review Board. OpenMP Application Programming Interface, verzija 5.1 (2020). openmp.org/specifications."
  - "Howard Oakley (2025). Updated CPU core frequencies for all current Apple silicon Macs. eclecticlight.co/2025/10/30/updated-cpu-core-frequencies-for-all-current-apple-silicon-macs."
  - "Amdahl, G. M. (1967). Validity of the single processor approach to achieving large scale computing capabilities. AFIPS Spring Joint Computer Conference."
  - "Intel Corporation. Intel Intrinsics Guide (AVX2). intel.com/content/www/us/en/docs/intrinsics-guide."
---

# Uvod

Praćenje zraka (ray tracing) pravi sliku tako što iz kamere kroz svaki piksel ispali
zraku i prati je kroz scenu: traži najbliži objekat koji zraka pogodi, odbija je od
materijala i ponavlja to do zadane dubine. Da bi slika bila bez šuma, kroz svaki piksel
se ispali stotine zraka (uzoraka). Najskuplji dio posla je pitanje "koji objekat zraka
prvo pogodi?". Naivno rješenje provjerava svaki objekat scene, pa vrijeme raste s brojem
objekata. BVH (Bounding Volume Hierarchy) je stablo kutija oko grupa objekata: ako zraka
promaši kutiju, preskače se sve što je u njoj.

Projekat P16 je imao jedan cilj: uzeti ispravan, ali spor ray tracer i izmjeriti koliko ga
mogu ubrzati tri stvari koje smo radili na predmetu: **BVH**, **paralelizacija na više
jezgri (OpenMP)** i **SIMD instrukcije (AVX2)**. Kao osnovu smo uzeli kod iz knjige
*Ray Tracing: The Next Week* [1, 2]. Sva mjerenja su rađena na finalnoj sceni iz knjige
(slika 1): pod od 400 kutija, oblak od 1000 malih sfera, staklo, metal, magla, tekstura
Zemlje i jedno malo svjetlo, ukupno oko 3400 objekata.

![Finalna scena na kojoj su rađena sva mjerenja, 400×400 piksela, 1000 uzoraka po pikselu, dubina 20.](finalna_scena.png){width=7.5cm}

Mjerili smo na četiri računara članova tima (tabela 1). Ako nije drugačije navedeno,
mjerimo samo vrijeme renderovanja (bez izgradnje scene i BVH-a), kao medijan tri
ponavljanja, za sliku 400×400 sa 100 uzoraka po pikselu (spp) i dubinom 20. Laptopi su
bili na punjaču, u režimu visokih performansi i bez drugih programa.

| Računar | Jezgre / niti | SIMD | Kompajler |
|---|---|---|---|
| Apple M5 | 4 brze (P) + 6 efikasnih (E) / 10 | NEON | Apple clang 21, libomp |
| Intel Core i5-1135G7 | 4 / 8 (hyper-threading) | AVX2, AVX-512 | MSVC 19.51, OpenMP 2.0 |
| Intel Core i5-7200U | 2 / 4 (hyper-threading) | AVX2 | Clang 23.1.7 |
| AMD Ryzen AI 9 HX 370 | 4 Zen 5 + 8 Zen 5c / 24 | AVX2, AVX-512 | — (samo profilisanje) |

: Računari na kojima smo mjerili.

# Tok projekta po checkpointima

Tabela 2 daje pregled cijelog projekta, a u nastavku sekcije je kratko opisan svaki
checkpoint s najvažnijim rezultatom.

| Checkpoint | Šta smo uradili | Najvažniji rezultat |
|---|---|---|
| 1 | Pregled 5 naučnih radova o BVH-u i paralelnom praćenju zraka | Plan: sekvencijalno bez BVH-a, s BVH-om, pa paralelno |
| 2 | Sekvencijalna verzija prema knjizi, pročišćen kod, CMake, mjerenje vremena | BVH ubrzava finalnu scenu ~38× |
| 3 | GLFW animacija, profilisanje, interaktivni pregled, uklanjanje sfere magle | `aabb::hit` uzima 25 % vremena; scena 36 % brža bez magle |
| 4 | Reprojekcija pomoću motion vektora, temelj za paralelizaciju, prva OpenMP i SIMD verzija | Paralelna slika bit po bit ista; prvi SIMD sporiji od skalarnog |
| 5 | `std::thread` vs OpenMP, 13 rasporeda, analiza efikasnosti, BVH4 + AVX2 | OpenMP 5,31× (M5); BVH4 + SIMD ~1,5× |

: Pregled checkpointa.

## Checkpoint 1: istraživanje

Pregledali smo pet radova: paralelnu izgradnju BVH-a s OpenMP zadacima [3], paralelno
grupisanje PLOC [4], BVH za dinamične scene [5], Embree, Intelovu biblioteku za brzo
praćenje zraka na CPU-u [6], i poboljšani algoritam izgradnje BVH-a [7]. Iz njih smo
izvukli dvije ideje koje su kasnije oblikovale projekat: izgradnju i obilazak stabla treba
mjeriti odvojeno, a na CPU-u se najveći dobitak dobija od paralelnog obilaska i od SIMD
testa više kutija odjednom, kako to radi Embree [6].

## Checkpoint 2: sekvencijalna verzija i BVH

Kod iz knjige smo prenijeli u naš repozitorij i pročistili: izbacili smo druge dvije
knjige serijala, web dokumentaciju i 106 slika koje program ne koristi, kao i zamućenje
pokreta (motion blur), jer povećava kutije u BVH-u i kvari mjerenje. Dodali smo jedan
CMake build, mjerenje vremena i uputstvo na bosanskom. Prvo mjerenje je pokazalo koliko
vrijedi sam BVH (slika 2): na sceni s ~480 sfera renderovanje je 2,8× brže, a na finalnoj
sceni s ~3400 objekata 38× brže. Što je objekata više, to BVH više štedi.

![Renderovanje sa i bez BVH-a, Apple M5, jedna nit, 20 uzoraka po pikselu (Checkpoint 2).](bvh_vs_bez_bvh.png){width=15.5cm}

## Checkpoint 3: animacija, profilisanje i interaktivni pregled

Uz biblioteku GLFW napravili smo program `animation`, koji renderuje kretanje kamere oko
scene, i program `interactive`, u kojem se kamera pomjera mišem, a slika postepeno čisti
dodavanjem po jednog uzorka po pikselu (vremenska akumulacija). Zatim smo sekvencijalnu
verziju pustili kroz profiler (Instruments na Apple M5, AMD uProf na Ryzenu), da vidimo gdje
odlazi vrijeme prije paralelizacije (slika 3).

![Deset metoda s najviše vlastitog vremena, Apple M5, jedna nit (Checkpoint 3). Plavo su dijelovi obilaska BVH-a.](profil_metode.png){width=13cm}

Izgradnja BVH-a traje samo 16 ms, a skoro sve vrijeme (99,8 %) odlazi na renderovanje.
Najskuplja metoda je test presjeka zrake s kutijom (`aabb::hit`, 25 %), a ukupno oko 60 %
vremena ide na traženje presjeka zrake sa scenom. Zato smo kasnije SIMD usmjerili baš na
test kutija. Primijetili smo i da finalna scena iz knjige cijelu scenu obavija velikom
sferom magle, koja pravi sivi šum u pozadini. Kad smo je izbacili, pozadina je postala
čista, a renderovanje 36 % brže (21,4 s → 13,7 s). Na kraju smo podrazumijevani kvalitet
podigli na 1000 uzoraka i dubinu 20, što sekvencijalno traje oko 110 s na M5.

## Checkpoint 4: reprojekcija i temelj za paralelizaciju

U interaktivnom pregledu se pri svakom pomjeranju kamere brisala cijela akumulirana slika.
Umjesto toga, staru sliku sada prebacujemo u novi pogled pomoću vektora kretanja (motion
vectors): za svaki piksel znamo koju tačku scene vidi, pa znamo i gdje je ta tačka bila u
starom pogledu [8]. Odluka da li se historija zadržava donosi se posebno za svaki od četiri
kvadranta slike. Odmah nakon okreta kamere za 5° greška je 22 umjesto 64, a brisanju treba
oko 64 nova uzorka da dođe do kvaliteta koji reprojekcija ima odmah (slika 4).
Reprojekcija traje 21–31 ms, manje od jednog prolaza akumulacije.

![Greška slike (RMSE u odnosu na referentnu sliku) nakon okreta kamere za 5°: brisanje bafera i reprojekcija (Checkpoint 4).](reprojekcija_rmse.png){width=9.5cm}

Drugi dio ovog checkpointa je bio **zajednički temelj za paralelizaciju**, bez kojeg ništa
kasnije ne bi bilo uporedivo:

- `std::rand()` nije bezbjedan za više niti i daje različite brojeve na MSVC-u i clangu.
  Zamijenili smo ga generatorom `std::mt19937` po niti, pa je scena ista na svim računarima.
- Nova funkcija `camera::render_row(j, ...)` renderuje jedan red slike i ne mijenja ništa
  zajedničko. Prije svakog reda generator dobije sjeme izvedeno iz broja reda, pa red dobija
  iste slučajne brojeve bez obzira na to koja ga nit renderuje. Zato **ispravna paralelna
  verzija mora dati bit po bit istu sliku kao sekvencijalna**, što skripte provjeravaju za
  svako mjerenje.
- Zapis o pogotku je sadržavao `shared_ptr` na materijal, čije kopiranje mijenja zajednički
  atomski brojač. Zamijenili smo ga običnim pokazivačem.
- Skripte za mjerenje zapisuju podatke o računaru, uzimaju medijan, provjeravaju sliku i
  pišu rezultate u CSV, a `merge_results.py` spaja rezultate svih računara.

Na tom temelju smo napravili prvu OpenMP verziju (2,92× sa 4 niti) i prvi SIMD test
kutije, koji je bio ispravan, ali 7–11 % sporiji od skalarnog (sekcija 4.1).

## Checkpoint 5: efikasnost i prava SIMD verzija

U posljednjem checkpointu smo napravili ručnu paralelizaciju sa `std::thread` i uporedili je
s OpenMP-om, izmjerili 13 OpenMP rasporeda na dva računara, objasnili zašto efikasnost opada
s brojem niti i napravili BVH4 sa AVX2 testom 4 kutije odjednom. Rezultati ovog checkpointa
su srž finalnog rješenja, pa su opisani u sekcijama 3 i 4.

# Najbolja paralelna verzija: OpenMP po redovima slike

## Kako radi

Pikseli su međusobno nezavisni, pa je najprirodnije podijeliti redove slike među nitima.
Zahvaljujući `render_row` iz Checkpointa 4 cijela paralelna verzija je jedna petlja:

```cpp
#pragma omp parallel for num_threads(thread_count) schedule(runtime)
for (int j = 0; j < height; j++)
    cam.render_row(j, world, &image[size_t(j) * width], seed);
```

Svaka nit piše samo svoje redove (red je 9600 bajtova, oko 150 linija keša), pa nema
zaključavanja ni dijeljenja linija keša među nitima (false sharing). BVH se tokom
renderovanja samo čita, pa ga niti dijele bez sinhronizacije. `schedule(runtime)` znači da
se raspored bira varijablom `OMP_SCHEDULE` [9], bez ponovnog prevođenja, što nam je
omogućilo da izmjerimo 13 rasporeda.

Za poređenje smo napravili i ručnu verziju sa `std::thread` (oko 200 linija: red poslova s
atomskim brojačem, statička, dinamička i guided podjela, po redovima i po pločicama 16×16 i
32×32). Mjerene naizmjenično na i5-1135G7, obje verzije su jednako brze (tabela 3), a
pločice nisu bile brže od redova. Zato smo zadržali samo OpenMP: isto ubrzanje uz jednu
liniju `#pragma`.

| Program | Raspored | OpenMP | `std::thread` |
|---|---|---:|---:|
| raytracer | `dynamic,1` | 3,51 s | 3,52 s |
| raytracer | `guided,1` | 3,70 s | 3,69 s |
| interactive | `dynamic,1` | 4,25 s | 4,25 s |
| interactive | `guided,1` | 4,29 s | 4,30 s |

: OpenMP i `std::thread`, i5-1135G7, 8 niti, 400×400, 50 spp, dubina 10 (sekvencijalno 12,19 s).

## Sekvencijalno naspram paralelno

Slika 5 pokazuje vrijeme renderovanja finalne scene za sekvencijalnu verziju i za 1 do 10
OpenMP niti, a slika 6 ubrzanje i efikasnost (ubrzanje podijeljeno brojem niti).

![Vrijeme renderovanja finalne scene: sekvencijalno (sivo) i s OpenMP-om (plavo), 400×400, 100 spp, dubina 20, raspored `dynamic,1`.](sekvencijalno_vs_paralelno.png){width=15.5cm}

![Ubrzanje (lijevo) i efikasnost (desno) OpenMP verzije u odnosu na sekvencijalnu. Isprekidana linija je idealno, linearno ubrzanje.](ubrzanje_efikasnost.png){width=15.5cm}

| Niti | Apple M5: vrijeme | Ubrzanje | Efikasnost | i5-1135G7: vrijeme | Ubrzanje | Efikasnost |
|---:|---:|---:|---:|---:|---:|---:|
| sekv. | 11,38 s | 1,00× | — | 30,92 s | 1,00× | — |
| 1 | 11,48 s | 0,99× | 99 % | 30,89 s | 1,00× | 100 % |
| 2 | 6,21 s | 1,83× | 92 % | 17,57 s | 1,76× | 88 % |
| 4 | 3,73 s | 3,05× | 76 % | 12,30 s | 2,51× | 63 % |
| 8 | 2,41 s | 4,72× | 59 % | **8,62 s** | **3,59×** | 45 % |
| 10 | **2,14 s** | **5,31×** | 53 % | — | — | — |

: Skaliranje OpenMP verzije, raspored `dynamic,1`.

OpenMP s jednom niti je jednako brz kao sekvencijalna petlja, dakle sama paralelizacija
skoro ništa ne košta. Na Apple M5 renderovanje s 10 niti traje 2,14 s umjesto 11,38 s
(**5,31×**), a na i5-1135G7 s 8 niti 8,62 s umjesto 30,92 s (**3,59×**). Sve slike su bit po
bit iste kao sekvencijalna.

Interaktivni pregled (`interactive`) skalira nešto slabije, jer se paralelna petlja pokreće
za svaki od 50 prolaza po jedan uzorak, a nakon svakog prolaza glavna nit računa prikazanu
sliku: 3,96× s 10 niti na M5 i 3,45× s 8 niti na i5. U Checkpointu 4 ova verzija je imala
barijeru svakih 16 redova (25 po prolazu), pa je bila 5–8 % sporija od `std::thread`
verzije. Sada je cijeli prolaz jedna paralelna petlja, a OpenMP nit 0 (glavna nit) između
svojih redova osvježava prozor. Nakon te izmjene OpenMP i `std::thread` su jednako brzi.

## Raspored posla je ključan

Prvi neočekivan rezultat bio je da podrazumijevani OpenMP raspored (`static`) daje lošo
ubrzanje. Razlog se vidi na slici 7: redovi slike ne traju jednako. Gornja trećina slike je
crna pozadina, gdje zraka odmah završi (oko 1 ms po redu), a donja polovina je pod od kutija,
staklo i magla, gdje se zraka odbija i do 20 puta (do 82 ms po redu). Najsporiji red je 78
puta sporiji od najbržeg.

![Vrijeme renderovanja svakog reda finalne scene, sekvencijalno, Apple M5, 100 spp, dubina 20.](vrijeme_po_redu.png){width=15cm}

`static` svakoj niti unaprijed da jedan neprekinut blok redova. Nit koja dobije pozadinu
završi za desetinku sekunde i zatim čeka nit koja je dobila pod. Mjerenjem rada svake niti
smo to direktno potvrdili (slika 8): s 10 niti i rasporedom `static` niti provedu 56 %
vremena čekajući, a s `dynamic,1` (nit uzima sljedeći red tek kad završi prethodni) samo
1,3 %.

![Vrijeme rada (plavo) i čekanja (sivo) svake od 10 niti na Apple M5. Lijevo `static`, desno `dynamic,1`.](rad_i_cekanje_po_niti.png){width=15cm}

Slika 9 poredi svih 13 rasporeda. Pravilo je jednostavno: **što su komadi posla manji, to
je bolje**, jer se skupi i jeftini redovi izmiješaju među nitima. Najbolji je `static,1`
(kružna podjela po jedan red, bez ikakve komunikacije među nitima): 5,22× na M5 naspram
3,12× za obični `static`, odnosno 4,07× naspram 2,76× na i5. `dynamic,1` je tek 1,5–8 %
sporiji, jer svaka nit za svaki red uzima broj iz zajedničkog brojača, ali radi dobro i kad
se ne zna kako je posao raspoređen po slici, pa je on podrazumijevani raspored u
`interactive`-u i skriptama.

![Ubrzanje za 13 OpenMP rasporeda (veličina komada 1, 4, 8 ili 16 redova), 400×400, 50 spp, dubina 10.](rasporedi.png){width=14.5cm}

## Zašto ubrzanje nije linearno

Ni s najboljim rasporedom 10 niti ne daje 10× ubrzanje. Kad čekanja više nema, razlog je
hardver: isti posao s više niti traje ukupno duže (na M5 s 10 niti zbir rada svih niti je
1,82 puta veći od sekvencijalnog vremena).

- **Apple M5 ima 4 brze i 6 sporijih jezgri** [10]. Niti 5–10 rade na efikasnim jezgrima,
  koja ovdje urade oko 0,4 posla brze jezgre. Realni maksimum je zato oko
  4 + 6 · 0,4 = 6,4×, a ne 10×; izmjerenih 5,31× je oko 83 % tog maksimuma.
- **Hyper-threading na Intelu.** i5-1135G7 ima 4 fizičke jezgre; niti 5–8 dijele jezgru s
  drugom niti, pa od 4 do 8 niti ubrzanje raste samo sa 2,51× na 3,59×. U odnosu na 4
  fizičke jezgre efikasnost je oko 90 %.
- **Niži takt i dijeljeni keš.** Kad radi jedna jezgra, procesor joj daje najveći takt;
  kad rade sve, takt pada zbog snage i temperature laptopa, a jezgre dijele keš i
  memoriju.

Sekvencijalni dio programa (Amdahlov zakon [11]) ovdje skoro ne utiče, jer je petlja po
redovima praktično cijeli mjereni posao.

# Najbolja vektorizacija: BVH4 sa AVX2

## Prvi pokušaj: zašto nije uspio

Pošto profil pokazuje da test kutije uzima 25 % vremena, prvi SIMD pokušaj (Checkpoint 4) je
u jedan AVX2 registar (4 broja tipa `double`) stavio ose x, y i z jedne kutije. Četvrto
mjesto je bilo prazno, a pakovanje podataka u registar, provjere posebnih slučajeva i
traženje minimuma i maksimuma unutar registra koštali su više nego što je račun uštedio.
Skalarni test uz to prekida čim prva osa pokaže promašaj. Rezultat: SIMD verzija je bila
0,89× (scena 10) odnosno 0,93× (scena 7) brzine skalarne na i5-7200U. Kompajler sam nije
vektorizovao ovaj test ni na clangu ni na MSVC-u (izvještaji o vektorizaciji), jer petlja ima
samo 3 prolaza i rani izlaz.

## Jedna zraka protiv 4 kutije

Druga verzija (`src/bvh4.h`) koristi ideju iz Embree-ja [6]: umjesto da jedan registar drži
jednu kutiju, **jedan registar drži istu osu četiri različite kutije**. Za to čvor stabla
mora imati 4 djeteta (BVH4), a granice njihovih kutija su zapisane po osama:
`lo[x][0..3]`, `lo[y][0..3]`, `lo[z][0..3]` i isto za gornje granice. Tada se jedna osa
četiri kutije učita jednom instrukcijom, sva 4 mjesta u registru rade koristan posao i nema
pakovanja ni redukcije [12]:

```cpp
for (int axis = 0; axis < 3; axis++) {
    __m256d orig = _mm256_set1_pd(rd.orig[axis]);   // ista vrijednost u sva 4 mjesta
    __m256d inv  = _mm256_set1_pd(rd.inv[axis]);
    __m256d t0 = _mm256_mul_pd(_mm256_sub_pd(_mm256_loadu_pd(n.lo[axis]), orig), inv);
    __m256d t1 = _mm256_mul_pd(_mm256_sub_pd(_mm256_loadu_pd(n.hi[axis]), orig), inv);
    t_lo = _mm256_max_pd(_mm256_min_pd(t0, t1), t_lo);   // najkasniji ulazak
    t_hi = _mm256_min_pd(_mm256_max_pd(t1, t0), t_hi);   // najraniji izlazak
}
int mask = _mm256_movemask_pd(_mm256_cmp_pd(t_lo, t_hi, _CMP_LT_OQ));  // pogođene kutije
```

Ostale odluke:

- BVH4 se gradi istim pravilima kao binarni BVH, a zatim se binarno stablo "sabije" u
  stablo sa 4 djeteta. Tako poređenje mjeri strukturu i SIMD, a ne bolji algoritam podjele.
- Čvorovi su u jednom nizu (bez `shared_ptr` i virtualnog poziva po čvoru), djeca se
  obilaze od bližeg ka daljem, a kutija koja počinje iza već nađenog pogotka se preskače.
- Opcija `--bvh` bira `binary` (stari BVH), `bvh4` (isto novo stablo, 4 kutije jedna za
  drugom, skalarno) i `bvh4-simd`. Razlika `binary` → `bvh4` je dobitak od strukture, a
  `bvh4` → `bvh4-simd` dobitak samo od SIMD-a.
- Redoslijed operanada u `min`/`max` je izabran tako da rezultat bude bit po bit isti kao
  skalarni, i kad je zraka paralelna sa stranicom kutije (NaN). Svih 9 scena daje identičnu
  sliku sa sve tri varijante.

## Rezultati

Na i5-1135G7 (slika 10, tabela 5) BVH4 sa SIMD-om je **1,47× brži** od skalarnog binarnog
BVH-a sekvencijalno, a 1,38–1,65× s OpenMP nitima. Od toga nova struktura donosi
1,17–1,37×, a sam SIMD još 1,15–1,21×. Za razliku od prvog pokušaja, ova SIMD verzija je
stvarno brža od skalarnog koda.

![Vrijeme renderovanja za binarni BVH, BVH4 i BVH4 sa AVX2 SIMD-om po broju niti, i5-1135G7, 400×400, 100 spp, dubina 20. Iznad grupe je ukupno ubrzanje binarni BVH → BVH4 + SIMD.](simd_bvh4.png){width=15cm}

| Niti | binarni BVH | BVH4 | BVH4 + SIMD | struktura | SIMD | ukupno |
|---:|---:|---:|---:|---:|---:|---:|
| sekv. | 29,77 s | 23,43 s | 20,29 s | 1,27× | 1,15× | **1,47×** |
| 1 | 33,10 s | 24,21 s | 20,08 s | 1,37× | 1,21× | **1,65×** |
| 2 | 19,73 s | 15,00 s | 12,41 s | 1,32× | 1,21× | **1,59×** |
| 4 | 13,40 s | 10,26 s | 8,47 s | 1,31× | 1,21× | **1,58×** |
| 8 | 9,28 s | 7,95 s | 6,75 s | 1,17× | 1,18× | **1,38×** |

: Ubrzanje od BVH4 strukture i od SIMD-a, i5-1135G7, `dynamic,1`.

SIMD i OpenMP se dopunjuju: OpenMP dijeli redove među jezgrima, a SIMD ubrzava posao unutar
svake jezgre. Dobitak je najmanji s 8 niti, jer brži kod brže udari u ograničenja
hyper-threadinga i memorije. Apple M5 nema AVX2, a NEON verziju nismo stigli napraviti, pa
smo tamo izmjerili samo strukturu: BVH4 je 1,13–1,18× brži od binarnog BVH-a.

# Sve zajedno: koliko smo ubrzali

Slika 11 prikazuje cijeli put na istoj sceni i s istim postavkama, korak po korak. Na
Intel i5-1135G7 finalna scena se sekvencijalno s binarnim BVH-om renderuje za 29,77 s, a s
BVH4, AVX2 SIMD-om i 8 OpenMP niti za 6,75 s, što je **4,4× brže**. Na Apple M5 put ide sa
11,38 s na 1,81 s (BVH4 i 10 niti), odnosno **6,3× brže**.

![Put do ubrzanja finalne scene: svaki korak dodaje jednu tehniku na prethodni. U zagradi je ubrzanje u odnosu na početnu sekvencijalnu verziju.](put_do_ubrzanja.png){width=15.5cm}

Tabela 6 sažima doprinos svake tehnike. Dobici se u velikoj mjeri množe: BVH smanjuje broj
testova po zraci, BVH4 i SIMD ubrzavaju svaki test, a OpenMP raspoređuje zrake na jezgre.

| Tehnika | Checkpoint | Ubrzanje | Mjereno na |
|---|---|---|---|
| BVH umjesto provjere svih objekata | 2 | ~38× (2,8× na sceni s 480 sfera) | Apple M5, 20 spp |
| Uklanjanje velike sfere magle | 3 | 1,56× (21,4 s → 13,7 s), čistija slika | Apple M5 |
| OpenMP po redovima, `dynamic,1` | 4, 5 | 5,31× (10 niti) / 3,59× (8 niti) | M5 / i5-1135G7 |
| Mali komadi umjesto `static` | 5 | 1,67× (5,22× naspram 3,12×) | Apple M5, 10 niti |
| Jedna petlja u `interactive`-u | 5 | uklonjeno 5–8 % zaostatka | i5-1135G7 |
| BVH4 (4 djeteta po čvoru) | 5 | 1,13–1,37× | M5 i i5-1135G7 |
| AVX2 SIMD, 4 kutije odjednom | 5 | 1,15–1,21× | i5-1135G7 |
| **BVH4 + SIMD + OpenMP** | **5** | **4,4× (i5) / 6,3× (M5)** | u odnosu na sekv. binarni BVH |

: Doprinos pojedinih tehnika.

Uz brzinu, jednako nam je važna bila i ispravnost: zbog sjemena po redu svaka paralelna i
SIMD verzija daje sliku identičnu sekvencijalnoj, i to je provjereno u svakom mjerenju
programa `raytracer` od Checkpointa 4 (kolona `image_check` u CSV fajlovima u `Project/benchmarks/results/`).

# Zaključak

Projekat je prošao put od pregleda literature do ray tracera koji je, na istom računaru i
istoj sceni, nekoliko puta brži od polazne verzije, uz potpuno istu sliku. Najveći
pojedinačni dobitak daje BVH (~38× na finalnoj sceni), jer mijenja broj testova po zraci.
Na to paralelizacija dodaje 5,3× na Apple M5 i 3,6× na Intel i5-1135G7, a BVH4 sa AVX2
SIMD-om još oko 1,5×.

Najvažnije što smo naučili:

1. **Paralelizacija je lakši dio, raspodjela posla je teži.** Jedna OpenMP linija je bila
   dovoljna, ali podrazumijevani `static` raspored je davao samo 3,1× na 10 niti, jer niti
   s pozadinom čekaju niti s podom. Mali komadi (`static,1`, `dynamic,1`) su to podigli na
   5,2×. Ručne niti (`std::thread`) nisu donijele ništa više od OpenMP-a.
2. **Ubrzanje ograničava hardver.** Kad čekanja nema, efikasnost i dalje pada zbog
   sporijih efikasnih jezgri, hyper-threadinga, nižeg takta i dijeljenog keša. U odnosu na
   ono što procesor stvarno može, efikasnost je 80–90 %.
3. **SIMD se isplati samo kad su podaci složeni za njega.** Test jedne kutije u SIMD
   registru je bio sporiji od skalarnog; tek kad smo promijenili strukturu stabla tako da
   registar drži 4 kutije, SIMD je donio 15–21 %.
4. **Mjerenje mora biti ponovljivo.** Generator po niti i sjeme po redu omogućili su da
   svaku paralelnu verziju automatski provjerimo poređenjem slike, a mjerenje u krugovima i
   medijan su uklonili uticaj zagrijavanja i pozadinskih programa.

Dalje bi se projekat mogao proširiti NEON verzijom BVH4 testa za ARM (Apple M5), boljom
izgradnjom stabla (SAH) [6, 7], paralelnom izgradnjom BVH-a [3, 4] i uzorkovanjem svjetla,
koje bi dalo čistiju sliku s manje uzoraka.
