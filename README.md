# BVH Ray Tracer (C++)

Path tracer u C++-u, rađen prema knjizi _Ray Tracing: The Next Week_ (Peter Shirley, Trevor David Black, Steve Hollasch). Projekat se fokusira na ubrzanje renderovanja pomoću **BVH** (Bounding Volume Hierarchy) strukture.

## Mogućnosti

**Kamera i uzorkovanje**

- Podesiva kamera (pozicija, smjer, vidno polje, omjer stranica)
- Antialiasing (više nasumičnih uzoraka po pikselu, `samples_per_pixel`)
- Defocus blur / dubinska oštrina

**Materijali**

- `lambertian` (difuzni)
- `metal` (refleksija, podesivi fuzz)
- `dielectric` (staklo, refrakcija)
- `diffuse_light` (izvor svjetlosti)
- `isotropic` (raspršenje u volumenima)

**Teksture**

- Jednobojna, šahovska (3D), slikovna (`stb_image`) i Perlin noise (turbulencija, mramor)

**Geometrija**

- Sfere (uključujući pokretne)
- Četverougao (`quad`) i kutije (`box`)
- Instance: `translate` i `rotate_y`
- Volumeni konstantne gustoće (`constant_medium`): dim i magla (u finalnoj sceni plava staklena sfera s maglom unutra; velika sfera magle oko cijele scene iz knjige je izbačena, vidi izvještaj za Checkpoint 3)

**Ubrzanje**

- `aabb` (axis-aligned bounding box, slab metoda)
- `bvh_node` (BVH stablo, podjela po najdužoj osi)

**Ostalo**

- Izlaz u **PPM** formatu
- Build sistem: **CMake**
- 9 ugrađenih scena (od jednostavnih sfera do Cornell boxa i finalne scene)

## Struktura projekta

```
Project/
├── CMakeLists.txt
├── src/              <- main.cc, animation.cc, interactive.cc i .h fajlovi (scenes.h: finalna scena, gl_display.h: GLFW prozor,
│                        parallel_render.h: sekvencijalno / OpenMP / std::thread renderovanje)
│   └── external/     <- stb_image.h
├── images/           <- earthmap.jpg (tekstura)
├── tools/            <- benchmark.py (mjerenje), merge_results.py (spajanje rezultata svih računara),
│                        benchmark_threads.py (rasporedi std::thread), benchmark_omp_vs_threads.py (OpenMP vs std::thread)
├── benchmarks/       <- results/*.csv: rezultati mjerenja sa svakog računara
└── output/           <- renderovane slike
```

## Build

Sve komande se pokreću iz foldera `Project/`.

**Windows (Visual Studio / MSVC):**

```
cmake -B build
cmake --build build --config Release
```

**Linux / macOS:**

```
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

`cmake -B ...` je potrebno ponoviti samo kad se mijenja `CMakeLists.txt`. Nakon izmjene koda dovoljna je druga komanda.

Preporučuje se **Release** build, koji je višestruko brži od Debug builda.

## Pokretanje

Prvo napravi folder za izlaz (samo jednom):

```
mkdir output
```

Pokretanje (slika se preusmjerava u PPM datoteku):

**DIGRESIJA:** za sljedeću komandu korisiti **cmd** umjesto PowerShell-a zbog ">" koji se drugačije čita u PowerShell-u

```
# Windows
build\Release\raytracer > output\image.ppm

# Linux / macOS
./build/Release/raytracer > output/image.ppm
```

Bez opcija se renderuje finalna scena 400×400, 1000 uzoraka, dubina 20. Opcije (`raytracer --help` ispiše sve):

| Opcija                                | Značenje                                                   | Podrazumijevano   |
| ------------------------------------- | ---------------------------------------------------------- | ----------------- |
| `--scene N`                           | scena, vidi [Odabir scene](#odabir-scene)                  | 10                |
| `--width W` / `--spp N` / `--depth D` | širina, uzorci po pikselu, dubina zrake                    | vrijednosti scene |
| `--mode M`                            | `sequential`, `openmp` ili `threads`                       | `sequential`      |
| `--threads T`                         | broj niti za `openmp` / `threads`, 0 = sve                 | 1                 |
| `--seed S`                            | sjeme slučajnih brojeva uzoraka (scena ostaje ista)        | 0                 |
| `--out FILE`                          | PPM u datoteku; `-` = standardni izlaz, `none` = bez slike | `-`               |
| `--schedule S`                        | `threads`: `static`, `dynamic` ili `guided`, opciono `,chunk` | `dynamic,1`    |
| `--tiles N`                           | `threads`: pločice N×N umjesto redova                      | 0 (redovi)        |
| `--stats`                             | `threads`: ispiši koliko je posla uradila svaka nit        | —                 |

Za `openmp` se raspored bira varijablom okruženja `OMP_SCHEDULE` (npr. `dynamic,1`).

Primjer: `./build/Release/raytracer --width 400 --spp 250 --depth 4 --out output/image.ppm`

Na kraju se ispiše vrijeme renderovanja (bez izgradnje scene i BVH-a) i red `RESULT ...` za skripte.

PPM se može otvoriti npr. u [ImageMagick](https://imagemagick.org/), GIMP-u, IrfanView-u ili online PPM vieweru.

## Animacija (GLFW)

Pored `raytracer`-a, build pravi i program `animation`, koji snima **finalnu scenu iz više uglova**: kamera se kreće po zatvorenoj putanji oko scene (obilazi je sa svih strana, primiče se i udaljava, penje se i spušta), a za svaku poziciju kamere renderuje se jedan frejm. Kad se frejmovi puste jedan za drugim, izgleda kao da se kamera kreće kroz scenu.

- Scena i BVH se grade **jednom**, a zatim se za svaki frejm pomjeri samo kamera.
- Frejm se po defaultu renderuje na **jednoj niti** (sekvencijalno). Opcijom `--threads` se redovi slike mogu podijeliti na više niti.
- U **GLFW** prozoru se vidi kako se trenutni frejm iscrtava red po red.
- Svaki gotov frejm se snima kao `output/frames/frame_XXXX.png`.
- Kad su svi frejmovi gotovi, prozor ih **pušta u petlji** kao video. Posljednji frejm se nastavlja na prvi, pa petlja nema skoka.

**GLFW:** ako je instaliran na sistemu (npr. `brew install glfw`), CMake ga koristi; ako nije, CMake ga sam preuzme i izgradi pri prvom `cmake -B ...` (potreban je internet). Animacija se može isključiti sa `-DBUILD_ANIMATION=OFF`.

### Pokretanje animacije, korak po korak

**1. Izgradi program** (iz foldera `Project/`). Prvi `cmake -B ...` preuzima GLFW, pa treba internet. Poslije izmjene koda dovoljna je samo druga komanda.

```
# Linux / macOS
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release

# Windows
cmake -B build
cmake --build build --config Release
```

**2. Pokreni animaciju**, takođe iz foldera `Project/` (inače se ne nađe tekstura `images/earthmap.jpg`):

```
# Linux / macOS
./build/Release/animation --frames 36 --width 200 --spp 20   # brzi pregled (~pola minute)
./build/Release/animation                                    # 72 frejma, 400x400, 1000 spp, dubina 20 (~2 h)

# Windows
build\Release\animation.exe --frames 36 --width 200 --spp 20
build\Release\animation.exe
```

Otvori se prozor u kojem se frejmovi iscrtavaju jedan po jedan. Kad su svi gotovi, animacija se sama pušta u petlji. Frejmovi ostaju snimljeni u `Project/output/frames/`.

Opcije:

| Opcija        | Značenje                                 | Podrazumijevano |
| ------------- | ---------------------------------------- | --------------- |
| `--frames N`  | broj frejmova za jedan krug kamere       | 72              |
| `--width W`   | širina = visina frejma u pikselima       | 400             |
| `--spp S`     | uzorci po pikselu                        | 1000            |
| `--depth D`   | maksimalna dubina zrake                  | 20              |
| `--fps F`     | brzina reprodukcije u prozoru            | 24              |
| `--threads T` | broj niti (0 = sva jezgra)               | 1               |
| `--out DIR`   | folder za PNG frejmove                   | `output/frames` |
| `--no-window` | samo renderuje PNG frejmove, bez prozora | —               |

Tasteri u prozoru tokom reprodukcije: `SPACE` pauza, `←`/`→` frejm nazad/naprijed, `↑`/`↓` brže/sporije, `ESC` ili `Q` izlaz. Zatvaranje prozora tokom renderovanja prekida rad (već snimljeni frejmovi ostaju).

Od frejmova se može napraviti video pomoću [ffmpeg](https://ffmpeg.org/):

```
ffmpeg -framerate 24 -i output/frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p output/animation.mp4
```

### Kvalitet animacije

Šum (zrnca na slici) dolazi od premalo uzoraka po pikselu. Finalna scena ima samo jedno malo svjetlo, pa većina zraka ne pogodi svjetlo i slika je zrnasta.

| Opcija    | Šta radi                                                | Uticaj na vrijeme                  |
| --------- | ------------------------------------------------------- | ---------------------------------- |
| `--spp`   | **najvažnija**: više uzoraka po pikselu daje manje šuma | linearno (2× spp = 2× vrijeme)     |
| `--width` | veća rezolucija, oštrija slika                          | kvadratno (2× širina = 4× vrijeme) |
| `--depth` | više odbijanja, svjetlije staklo i sjene                | malo                               |

Šum opada sa korijenom iz spp: 4× više uzoraka daje upola manje šuma.

Procjena trajanja za 72 frejma (Apple M5, 1 nit, scena bez velike sfere magle; preračunato iz izmjerenih ~110 s za jednu sliku 400×400 sa 1000 spp i dubinom 20):

| Komanda                                               | Po frejmu | Ukupno  |
| ----------------------------------------------------- | --------- | ------- |
| `--width 200 --spp 50`                                | ~1,4 s    | ~2 min  |
| `--width 400 --spp 50`                                | ~5,5 s    | ~7 min  |
| `--width 400 --spp 250`                               | ~28 s     | ~33 min |
| podrazumijevano (`--width 400 --spp 1000 --depth 20`) | ~110 s    | ~2,2 h  |

Savjeti:

- **Probaj kvalitet na jednom frejmu** prije dugog rendera: `--frames 1` snimi samo `frame_0000.png`.
- **Manje frejmova skraćuje vrijeme:** `--frames 48 --fps 16` daje isti krug kamere za 2/3 vremena, ali je kretanje malo manje glatko.
- **Dugi render bez prozora:** dodaj `--no-window`. Frejmovi se snimaju jedan po jedan, pa se prekidom ne gube već gotovi.

**Napomena:** svaka nit ima svoj generator slučajnih brojeva (`rtw_generator()` u `rtweekend.h`), pa i `raytracer` i `interactive` mogu raditi na više niti (vidi [OpenMP](#openmp-parallel-rendering) i [std::thread](#stdthread-renderovanje-osoba-3)). `raytracer` je sekvencijalan samo uz `--mode sequential` (podrazumijevano).

## Interaktivni pregled s vremenskom akumulacijom (GLFW)

Program `interactive` prikazuje finalnu scenu u prozoru u kojem se kamera pomjera mišem ili tastaturom. Koristi **vremensku (progresivnu) akumulaciju** (temporal accumulation): svaki prolaz renderuje samo **1 uzorak po pikselu** i dodaje ga u bafer. Prozor prikazuje prosjek svih dosadašnjih prolaza, pa se slika pojavi nakon prvog prolaza i postepeno postaje čistija (šum opada kao 1/√N). Kad se kamera pomjeri, bafer se **ne briše cijeli**: stara slika se reprojektuje pomoću **motion vektora** (vidi ispod), a briše se samo onaj dio slike koji se previše pomjerio.

Prolaz se može renderovati na više niti (`--mode`):

- **`openmp`** (podrazumijevano ako je build s OpenMP-om): cijeli prolaz je **jedan** `#pragma omp parallel for`, pa se niti sreću samo na kraju prolaza. OpenMP nit 0 je glavna nit; ona nakon svojih redova opslužuje prozor, najviše `--refresh-hz` puta u sekundi. Broj niti: `OMP_NUM_THREADS`, raspored: `OMP_SCHEDULE`.
- **`threads`**: radne `std::thread` niti renderuju, a glavna nit samo opslužuje prozor (vidi [std::thread](#stdthread-renderovanje-osoba-3)).
- **`sequential`**: ista petlja kao `openmp`, ali na jednoj niti.

U svim načinima se GLFW i OpenGL pozivaju samo iz glavne niti, a pomjeranje kamere usred prolaza zaustavi prolaz, uradi reprojekciju i pokrene novi.

Build je isti kao za animaciju (`cmake --build build/Release`). Pokretanje iz foldera `Project/`:

```
# Linux / macOS
./build/Release/interactive

# Windows
build\Release\interactive.exe
```

| Kontrola                     | Akcija                                                                |
| ---------------------------- | --------------------------------------------------------------------- |
| prevlačenje mišem / strelice | kamera kruži oko scene                                                |
| `W` / `S` ili scroll         | primicanje / udaljavanje                                              |
| `V`                          | prebacivanje između slike i prikaza motion vektora zadnjeg pomjeranja |
| `R`                          | povratak na početni pogled                                            |
| `P`                          | snimi trenutnu sliku u `output/accumulated_<spp>spp_XX.png`           |
| `ESC` ili `Q`                | izlaz                                                                 |

U naslovu prozora piše koliko uzoraka ima najmanje konvergiran piksel, koliko je vremena prošlo od zadnjeg potpunog brisanja i koliko kvadranata (od 4) je zadržalo historiju pri zadnjem pomjeranju. Kad se dostigne `--max-spp`, renderovanje stane i program čeka sljedeći pokret.

| Opcija             | Značenje                                                                                                                                                 | Podrazumijevano |
| ------------------ | -------------------------------------------------------------------------------------------------------------------------------------------------------- | --------------- |
| `--width W`        | širina = visina slike                                                                                                                                    | 400             |
| `--depth D`        | maksimalna dubina zrake                                                                                                                                  | 20              |
| `--max-spp N`      | zaustavi akumulaciju na N uzoraka                                                                                                                        | 1000            |
| `--clamp C`        | ograniči svjetlinu svakog uzorka na C (vidi ispod)                                                                                                       | 0 (isključeno)  |
| `--keep-motion PX` | kvadrant čiji je prosječni motion vektor najviše PX piksela zadržava historiju                                                                           | 3               |
| `--move-history N` | kvadrant koji se pomjerio više od praga zadrži reprojektovanu sliku s težinom samo N uzoraka, pa je novi uzorci postepeno zamijene (0 = obriši kvadrant) | 32              |
| `--history-cap N`  | iz historije zadrži najviše N uzoraka po pikselu, pa novi uzorci brže zamijene stare                                                                     | 0 (sve)         |
| `--no-reproject`   | briši cijeli bafer pri svakom pomjeranju (staro ponašanje, za poređenje)                                                                                 | —               |
| `--move-test DEG`  | uz `--no-window`: nakon akumulacije okreni kameru za DEG stepeni, reprojektuj, ispiši pomak po kvadrantima i snimi slike                                 | —               |
| `--out DIR`        | folder za snimljene slike                                                                                                                                | `output`        |
| `--no-window`      | bez prozora: akumulira do `--max-spp` s početnog pogleda, ispiše vremena, snimi PNG i izađe                                                              | —               |
| `--mode M`         | `openmp`, `threads` ili `sequential` (vidi gore)                                                                                                         | `openmp` ako postoji, inače `sequential` |
| `--threads T`      | `threads`: broj radnih niti, 0 = sve                                                                                                                     | 0               |
| `--schedule S`     | `threads`: `static`, `dynamic` ili `guided`, opciono `,chunk`                                                                                            | `dynamic,1`     |
| `--tiles N`        | `threads`: pločice N×N umjesto redova                                                                                                                    | 0 (redovi)      |
| `--refresh-hz N`   | koliko puta u sekundi se prozor najviše osvježava dok traje renderovanje                                                                                 | 30              |

### Reprojekcija pomoću motion vektora i odluka po kvadrantima

Za svaki piksel se pamti mali **G-buffer**: pozicija u svijetu prve površine koju pogodi zraka kroz centar piksela. Kad se kamera pomjeri:

1. Za svaki piksel **novog** pogleda ispali se jedna primarna zraka (bez odbijanja) i dobije pozicija P.
2. P se projektuje u **stari** pogled. Razlika nove i stare pozicije piksela je **motion vektor** tog piksela.
3. Stara akumulirana boja i broj uzoraka uzimaju se bilinearno sa stare pozicije, ali samo od susjeda koji su vidjeli istu površinu (G-buffer pozicije bliže od 1,5 % udaljenosti od kamere). Ako takvog susjeda nema, to je **disokluzija** (površina ranije nije bila vidljiva) ili je piksel došao izvan stare slike, pa kreće od nule.
4. Slika se dijeli na **4 kvadranta**. Za svaki se računa prosječna dužina motion vektora (samo pikseli koji vide površinu: pozadina je jednobojna, pa je njena historija uvijek tačna). Ako je pomak mali (≤ `--keep-motion`), kvadrant **zadržava** reprojektovanu sliku. Ako je veći, kvadrant se **ne briše**, nego zadrži reprojektovanu sliku s težinom samo 32 uzorka (`--move-history`), pa je novi uzorci postepeno zamijene i greške reprojekcije nestanu. Vrijednost 32 je izabrana mjerenjem: težina 8 je u prvim uzorcima davala veću grešku, a puna historija nakon 512 uzoraka ostavlja veću grešku od brisanja (vidi izvještaj za Checkpoint 4). Od nule kreću samo pikseli bez historije (crni rubovi). Sljedeći prolazi troše uzorke samo na piksele koji ih još trebaju (piksel s `--max-spp` uzoraka se preskače).

Reprojekcija je za 400×400 oko 21–31 ms na Apple M5 (160 000 primarnih zraka), dok je jedan prolaz s dubinom 20 oko 130 ms. Mjerenje s `--move-test` nakon 100 spp:

| okret kamere | gore lijevo | gore desno | dolje lijevo | dolje desno |
| ------------ | ----------- | ---------- | ------------ | ----------- |
| 0,5°         | 1,34 px     | 1,92 px    | 0,99 px      | 1,28 px     |
| 1°           | 2,68 px     | 3,85 px    | 1,99 px      | 2,57 px     |
| 3°           | 8,16 px     | 11,64 px   | 5,86 px      | 7,82 px     |

Historija se pronađe za 98–100 % piksela pri okretu od 1°, a za 92–100 % pri okretu od 3°. S pragom od 3 px okret od 1° samo gornjem desnom kvadrantu spusti težinu na 32 uzorka, a ostala tri zadržavaju svojih 100 spp. Prevlačenje mišem okreće kameru za 0,3° po pikselu pomjeraja miša, pa samo vrlo polagano prevlačenje ostaje ispod praga. Zato se kvadrant koji je prešao prag ne briše: u prvoj verziji, koja je takve kvadrante brisala, pri običnom pomjeranju kamere čitava slika se renderovala ispočetka.

```
./build/Release/interactive --no-window --max-spp 100 --move-test 1
```

Reprojekcija je tačna za difuzne površine. Kod metala i stakla boja zavisi od smjera gledanja, pa zadržana historija tu nije sasvim tačna. Zato postoji `--history-cap` koji ograniči koliko starih uzoraka ostaje.

**Clamp (ograničavanje svijetlih uzoraka):** rijetki, vrlo svijetli uzorci (npr. zraka koja se rasprši u magli i zatim pogodi malo svjetlo) prave svijetle tačkice koje se dugo ne usrednje. `--clamp C` svaki uzorak čija je najveća komponenta boje veća od C proporcionalno umanji na C. Šum se smanji, ali se gubi dio svjetlosti, pa je slika tamnija. Mjerenje na 300×300 i 300 spp (urađeno dok je scena još imala veliku sferu magle):

| `--clamp`      | šum u tamnoj pozadini | šum na podu | prosječna svjetlina                      |
| -------------- | --------------------- | ----------- | ---------------------------------------- |
| 0 (isključeno) | 24,0                  | 14,8        | 68,3                                     |
| 10             | 24,0                  | 14,8        | 68,3 (nema efekta, svjetlo ima jačinu 7) |
| 3              | 16,3                  | 10,9        | 54,7                                     |
| 1              | 9,7                   | 6,3         | 37,8                                     |

`--clamp 3` smanjuje šum za oko 30 %, ali je slika oko 20 % tamnija. Najveći dio šuma u ovoj sceni ne dolazi od pojedinačnih tačkica nego od malog broja uzoraka koji pogode svjetlo, pa ga clamp ne može ukloniti bez potamnjenja. Za to bi trebalo uzorkovanje svjetla (light sampling).

Za mjerenje se koristi `--no-window`. Primjer s istim parametrima kao brza verzija scene 9 u `raytracer`-u:

```
./build/Release/interactive --no-window --width 400 --depth 4 --max-spp 250
```

Na Apple M5 (finalna scena bez velike sfere magle) prva slika (1 spp) se pojavi za oko 0,08 s, 50 spp nakon oko 3,2 s, a 250 spp nakon oko 16,2 s. `raytracer` za istu sliku (`final_scene(400, 250, 4)`) treba oko 13,7 s, ali prvu sliku daje tek na kraju. Akumulacija je ukupno nešto sporija jer se nakon svakog prolaza ponovo računa prikazana slika (prosjek i gama korekcija za svaki piksel).

## Odabir scene

Opcija `--scene N`:

| #   | Scena                                                                                  |
| --- | -------------------------------------------------------------------------------------- |
| 1   | `bouncing_spheres`                                                                     |
| 2   | `checkered_spheres`                                                                    |
| 3   | `earth`                                                                                |
| 4   | `perlin_spheres`                                                                       |
| 5   | `quads`                                                                                |
| 6   | `simple_light`                                                                         |
| 7   | `cornell_box`                                                                          |
| 8   | `cornell_smoke`                                                                        |
| 9   | `final_scene` 800×800, 10000 uzoraka, dubina 40: visok kvalitet (traje vrlo dugo)      |
| 10  | `final_scene` 400×400, 1000 uzoraka, dubina 20: podrazumijevano, oko 110 s na Apple M5 |

Brza testna verzija finalne scene, s kojom su rađena mjerenja u Checkpointima 2 i 3: `--width 400 --spp 250 --depth 4` (oko 14 s).

Što su veći `samples_per_pixel` i `max_depth`, slika je kvalitetnija, ali je renderovanje sporije.

**Napomena 1:** scene 3 i 9 koriste `images/earthmap.jpg`. Datoteka mora biti dostupna pri pokretanju, inače se tekstura neće učitati.

**Napomena 2:** scena 1 je brskorisna jer je motion blur izbačen iz koda

## Paralelizacija (Checkpoint 4): dogovor za tim

Sve tri tehnike se mjere na četiri računara, pa svi koriste isti kod za mjerenje i isti način
podjele posla. Ovo je urađeno kao zajednički temelj (osoba 1):

- **Slučajni brojevi:** svaka nit ima svoj `std::mt19937` (`rtweekend.h`). `std::rand()` nije bezbjedan za više niti i daje **različite brojeve na MSVC-u i clang/gcc-u**, pa bi i5-7200U (MSVC) imao drugačiju scenu od ostalih. `mt19937` je isti na svim kompajlerima, pa je scena ista na sva četiri računara. (Zbog toga se visine kutija i položaj malih sfera razlikuju od slika iz ranijih izvještaja; sekvencijalno vrijeme je ostalo isto, oko 3,3 s za 300×300, 50 spp, dubina 20 na Apple M5.)
- **`hit_record::mat`** je običan pokazivač (`const material*`), a ne `shared_ptr`, pa kopiranje pogotka ne mijenja zajednički brojač referenci (atomska operacija koja usporava niti).
- **`camera::render_row(j, world, out, seed)`** renderuje jedan red slike. Prije reda se generator niti postavi na sjeme koje zavisi samo od reda, pa **ispravna paralelna verzija daje bit po bit istu sliku kao sekvencijalna**, bez obzira koja nit renderuje koji red. Funkcija ne dira ništa zajedničko, pa je više niti smije zvati istovremeno.
- **`src/parallel_render.h`** je jedino mjesto gdje se slika dijeli među nitima. `render_sequential` je urađen, `render_openmp` (osoba 2) i `render_threads` (osoba 3) također. Način koji nije dostupan vraća `false`, a tada `raytracer` izlazi s kodom 3. **Oblik ovih funkcija se ne mijenja bez dogovora.** (`render_threads` i `render_image` su dobili samo dodatni parametar `thread_schedule` s podrazumijevanom vrijednošću, pa stari pozivi rade kao prije.)
- SIMD (osoba 4) ubrzava posao unutar `render_row` (npr. `aabb::hit`, oko 25 % vremena), uključuje se pri buildu i kombinuje se s oba načina.

### Mjerenje na svom računaru

Iz foldera `Project/`, nakon Release builda (`python` umjesto `python3` na Windowsu):

```
python3 tools/benchmark.py --quick              # provjera da sve radi (~1 min), rezultat ne commitati
python3 tools/benchmark.py                      # pravo mjerenje: 400x400, 100 spp, dubina 20, 3 ponavljanja
python3 tools/benchmark.py --variant simd --build build-simd   # SIMD build, poseban build folder
```

Skripta zapiše procesor, jezgre, OS i kompajler, pokrene sve načine za 1, 2, 4, ... niti i
sve logičke jezgre, uporedi svaku sliku sa sekvencijalnom (`identical` ili RMSE) i upiše
rezultat u `benchmarks/results/<procesor>_<varijanta>_<datum>.csv`. Taj CSV se commituje.
Na kraju `python3 tools/merge_results.py` spoji sve CSV-ove u `benchmarks/summary.md`.
Laptop treba biti na punjaču, u režimu visokih performansi, s ugašenim ostalim programima.

### Računari i šta to znači za build

| Računar                                             | Arhitektura | SIMD                  | Napomena                                                                                                 |
| --------------------------------------------------- | ----------- | --------------------- | -------------------------------------------------------------------------------------------------------- |
| Apple M5 (10 jezgri: 4 P + 6 E), macOS, Apple clang | ARM64       | NEON                  | OpenMP: `brew install libomp` (Apple clang ga nema)                                                      |
| AMD Ryzen AI 9 HX 370                               | x86-64      | SSE4.2, AVX2, AVX-512 |                                                                                                          |
| Intel Core i5-7200U (2 jezgre / 4 niti), MSVC       | x86-64      | SSE4.2, AVX2          | MSVC: `/openmp` je OpenMP 2.0 (brojač petlje mora biti `int`, nema `collapse`); `/openmp:llvm` za noviji |
| Intel Core i5-1135G7 (4 jezgre / 8 niti)            | x86-64      | SSE4.2, AVX2, AVX-512 |                                                                                                          |

Zajednički SIMD skup za sva tri x86 računara je **AVX2** (sa SSE kao osnovom), a M5 ima samo
**NEON**. SIMD kod zato treba imati x86 granu (`<immintrin.h>`, radi i na MSVC-u), ARM granu
(`<arm_neon.h>`) i skalarnu rezervu. GCC/Clang vector extensions ne rade na MSVC-u.
Svako builda kod kod sebe; ne prenosite binarni fajl s `-march=native` na drugi računar.

---

## OpenMP Parallel Rendering

OpenMP is used to speed up both the offline `raytracer` and the progressive `interactive` renderer by distributing image rows across CPU threads.

### Implementation

- **Offline renderer:** `#pragma omp parallel for` processes independent image rows. `--threads N` selects the thread count, while `schedule(runtime)` allows `static`, `dynamic`, or `guided` scheduling through `OMP_SCHEDULE`. Deterministic per-row random seeds allow output comparison with sequential rendering.
- **Interactive renderer:** One `#pragma omp parallel for` covers the whole pass (one sample per pixel), so the threads meet only once, at the end of the pass. OpenMP thread 0 is the main thread: after each of its own rows it services GLFW events and redraws the window, at most `--refresh-hz` times per second (default 30). A camera move stops the pass (the other threads skip their remaining rows), the image is reprojected and a new pass starts. Each thread updates separate pixels; the displayed image is written under a mutex. Use `OMP_NUM_THREADS` to set the thread count and `OMP_SCHEDULE` for the schedule. Random sampling may vary between schedules.
  (An earlier version started a parallel loop for every 16 rows; the barrier after every batch made it about 5 % slower than the `std::thread` version with `dynamic,1`, see [Comparison with std::thread](#comparison-with-stdthread).)
- **CMake:** `find_package(OpenMP)` detects OpenMP and links `OpenMP::OpenMP_CXX` to both targets when available. The code also supports builds without OpenMP.

### Build and run (Windows CMD)

Run these commands from the `Project` directory:

```cmd
cmake -S . -B build
cmake --build build --config Release
```

Check for `OpenMP found: enabled` in CMake output.

```cmd
:: Sequential reference
.\build\Release\raytracer.exe --scene 10 --width 200 --spp 10 --depth 5 --mode sequential --out test_sequential.ppm

:: OpenMP ray tracer
set OMP_SCHEDULE=guided,1
.\build\Release\raytracer.exe --scene 10 --width 200 --spp 10 --depth 5 --mode openmp --threads 4 --out test_openmp.ppm

:: Interactive renderer (--mode openmp is the default when built with OpenMP)
set OMP_NUM_THREADS=4
set OMP_SCHEDULE=dynamic,1
.\build\Release\interactive.exe --mode openmp --width 400 --depth 10 --max-spp 50
```

### Python benchmark scripts

Both scripts use the Python standard library and should be run after building the Release executables.

**`benchmark_openmp.py` — scheduling benchmark**

Runs a sequential baseline and then tests `static`, `dynamic`, and `guided` schedules for each specified chunk size. It repeats each configuration, reads `render_s` from the ray tracer's output, and calculates average times, speedup, and efficiency. Scene/BVH build time is excluded.

```cmd
python benchmark_openmp.py --scene 10 --width 400 --spp 50 --depth 10 --threads 4 --repeats 3 --chunks 1 4 16 64 --output-dir benchmark_results/retest_openmp
```

**`benchmark_interactive.py` — thread scaling benchmark**

Runs the interactive renderer with `--no-window` using different `OMP_NUM_THREADS` values and a fixed schedule. It repeats each run, reads the `Reached N spp in X s` timing, and calculates speedup and efficiency relative to one thread. The timing includes progressive rendering work but excludes scene construction.

```cmd
python benchmark_interactive.py --width 400 --depth 10 --spp 50 --threads 1 2 4 8 --repeats 5 --schedule guided,1 --out benchmark_results/retest_interactive
```

Both scripts write:

- **`raw_results.csv`:** Each individual run and its measured time.
- **`summary.csv`:** Statistics per configuration (mean, median, min/max, speedup, efficiency).

The interactive script also saves rendered images in run-specific folders under `images/`. The scripts measure **performance**, not image correctness.

### Benchmark results

**Offline ray tracer:** Scene 10, 400 × 400, 50 spp, depth 10, 4 threads; 3 runs per configuration.

| Chunk |   Static |  Dynamic |       Guided |
| ----: | -------: | -------: | -----------: |
|     1 | 3.2953 s | 3.2849 s | **3.2419 s** |
|     4 | 3.4341 s | 3.3468 s |     3.3248 s |
|    16 | 3.6463 s | 3.7262 s |     3.7000 s |
|    64 | 4.1443 s | 4.1706 s |     3.9140 s |

Best measured configuration: **`guided,1` — 3.2419 s, 2.92× speedup** over the sequential baseline. Results may vary between runs and machines.

**Interactive renderer:** 400 × 400, depth 10, 50 spp, `guided,1`; 5 runs per thread count. Measured with the earlier version (a parallel loop for every 16 rows); for the current version see [Comparison with std::thread](#comparison-with-stdthread).

| Threads |    Mean time |   Speedup | Efficiency |
| ------: | -----------: | --------: | ---------: |
|       1 |    11.5403 s |     1.00× |     100.0% |
|       2 |     6.6235 s |     1.74× |      87.1% |
|       4 |     4.0913 s |     2.82× |      70.5% |
|       8 | **3.2226 s** | **3.58×** |      44.8% |

### Correctness tests

- **Image equality:** A 200 × 200, 10-spp, depth-5 test produced identical SHA-256 hashes for sequential and 4-thread OpenMP PPM images. Render times were 0.3861 s and 0.1331 s (**2.90× speedup**). Verify with `certutil -hashfile test_sequential.ppm SHA256` and the same command for `test_openmp.ppm`.
- **Interactive window:** Camera movement in the middle of a pass, saving a PNG and closing the window work with eight OpenMP threads (one parallel region per pass).
- **Reprojection:** `--move-test 10 --after-spp 4 --no-window` completed successfully; the 10-degree camera orbit reprojection took **12.25 ms**, and output images were saved.

---

## std::thread renderovanje (osoba 3)

Ručne niti (`std::thread`), bez OpenMP-a. Kod je u `src/parallel_render.h` (`work_queue`,
`thread_runner`, `render_threads`), polazna tačka je bio `render_worker` iz `animation.cc`.

**Jedinice posla:** redovi (podrazumijevano) ili pločice `N×N` piksela (`--tiles N`).

**Podjela posla (`--schedule`):**

| Raspored    | Kako nit dobija posao                                                                                     |
| ----------- | --------------------------------------------------------------------------------------------------------- |
| `static`    | nit k unaprijed dobije jedan neprekinut blok `[k·n/T, (k+1)·n/T)`, bez ikakve komunikacije među nitima      |
| `static,c`  | blokovi od `c` jedinica dijele se kružno (nit k dobija blokove k, k+T, k+2T, ...)                          |
| `dynamic,c` | zajednički `std::atomic<int>` brojač, nit koja završi uzme sljedećih `c` jedinica (`fetch_add`)            |
| `guided,c`  | kao dynamic, ali veličina uzimanja je `ceil(preostalo / T)`, najmanje `c`; uzima se `compare_exchange` petljom |

Redovi daju **bit po bit istu sliku kao sekvencijalna verzija** (sjeme po redu). Pločice imaju
sjeme po pločici, pa daju istu sliku za svaki broj niti i svaki raspored, ali se od slike po
redovima razlikuju u šumu (statistički je isti).

```cmd
:: raytracer
.\build\Release\raytracer.exe --scene 10 --mode threads --threads 8 --schedule dynamic,1 --out none
.\build\Release\raytracer.exe --scene 10 --mode threads --threads 8 --schedule guided,4 --tiles 32 --stats --out none

:: interactive: radne niti renderuju, glavna nit samo opslužuje GLFW prozor
.\build\Release\interactive.exe --mode threads --threads 8 --schedule dynamic,1
```

`--stats` ispiše za svaku nit koliko je jedinica uradila i kada je ostala bez posla, pa se
vidi neravnoteža (kod `static` prva nit završi nakon nekoliko % vremena, jer su gornji redovi
nebo i skoro ništa ne koštaju).

**interactive `--mode threads`:** jedan prolaz (jedan uzorak po pikselu) renderuju radne
niti. Glavna nit čeka događaje (`glfwWaitEventsTimeout`), prikazuje sliku dok se puni i
odmah reaguje na pomjeranje kamere: zaustavi niti (`cancel`), uradi reprojekciju i pokrene
novi prolaz. Zadnja nit koja završi prolaz probudi glavnu nit sa `glfwPostEmptyEvent()`.
GLFW i OpenGL se pozivaju samo iz glavne niti. Bez `--mode` interactive koristi OpenMP (ako
je uključen).

**Poređenje rasporeda:** `python tools/benchmark_threads.py` (sve kombinacije rasporeda,
redova/pločica i broja niti, provjera slike, CSV u `benchmarks/results/`).

### Comparison with std::thread

`python tools/benchmark_omp_vs_threads.py` pokreće OpenMP i `std::thread` s istim rasporedom,
brojem niti i slikom, naizmjenično, i za svako poređenje upiše presudu (`openmp faster`,
`threads faster` ili `same (within noise)`). Prije mjerenja provjeri da je laptop na punjaču
i da nije uključena štednja energije (inače stane, osim uz `--force`).

```cmd
python tools/benchmark_omp_vs_threads.py
python tools/benchmark_omp_vs_threads.py --programs interactive --threads 1,2,4,8 --repeats 7
```

Rezultati na Intel Core i5-1135G7 (4 jezgre / 8 niti), 400×400, 50 spp, dubina 10, 8 niti,
na punjaču, režim „best performance”:

| Program | Raspored | OpenMP | std::thread | Presuda |
|---|---|---|---|---|
| raytracer | `static` | 5,52 s | 5,44 s | isto |
| raytracer | `dynamic,1` | 4,01 s | 3,98 s | isto |
| raytracer | `guided,1` | 3,99 s | 3,97 s | isto |
| interactive, stara OpenMP verzija (blokovi od 16 redova) | `dynamic,1` | 5,10 s | 4,84 s | `std::thread` 5 % brži |
| interactive, jedan `omp parallel` po prolazu | `dynamic,1` | 4,25 s | 4,25 s | isto |
| interactive, jedan `omp parallel` po prolazu | `guided,1` | 4,29 s | 4,30 s | isto |

Raytracer je mjeren s 5, a interactive sa 7 ponavljanja (medijan). Mjerenja interactive su
iz različitih pokretanja, pa se porede OpenMP i `std::thread` unutar istog reda, a ne
apsolutna vremena između redova. S istim dizajnom (bez barijere svakih 16 redova) OpenMP i
ručne niti su jednako brzi. `static` se ne preporučuje ni u jednoj verziji: gornji redovi su
nebo, pa niti s tim redovima brzo završe i čekaju.

### macOS

OpenMP support may require Homebrew LLVM and `libomp`:

```bash
brew install llvm libomp
cmake -S . -B build -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"
cmake --build build --config Release
```

Check that CMake detects OpenMP; additional library paths may be needed. **macOS compilation has not been verified.**
