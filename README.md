# BVH Ray Tracer (C++)

Path tracer u C++-u, rađen prema knjizi *Ray Tracing: The Next Week* (Peter Shirley, Trevor David Black, Steve Hollasch). Projekat se fokusira na ubrzanje renderovanja pomoću **BVH** (Bounding Volume Hierarchy) strukture.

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
├── tools/            <- benchmark.py (mjerenje), merge_results.py (spajanje rezultata svih računara)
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

| Opcija | Značenje | Podrazumijevano |
|---|---|---|
| `--scene N` | scena, vidi [Odabir scene](#odabir-scene) | 10 |
| `--width W` / `--spp N` / `--depth D` | širina, uzorci po pikselu, dubina zrake | vrijednosti scene |
| `--mode M` | `sequential`, `openmp` ili `threads` | `sequential` |
| `--threads T` | broj niti za `openmp` / `threads`, 0 = sve | 1 |
| `--seed S` | sjeme slučajnih brojeva uzoraka (scena ostaje ista) | 0 |
| `--out FILE` | PPM u datoteku; `-` = standardni izlaz, `none` = bez slike | `-` |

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

| Opcija | Značenje | Podrazumijevano |
|---|---|---|
| `--frames N` | broj frejmova za jedan krug kamere | 72 |
| `--width W` | širina = visina frejma u pikselima | 400 |
| `--spp S` | uzorci po pikselu | 1000 |
| `--depth D` | maksimalna dubina zrake | 20 |
| `--fps F` | brzina reprodukcije u prozoru | 24 |
| `--threads T` | broj niti (0 = sva jezgra) | 1 |
| `--out DIR` | folder za PNG frejmove | `output/frames` |
| `--no-window` | samo renderuje PNG frejmove, bez prozora | — |

Tasteri u prozoru tokom reprodukcije: `SPACE` pauza, `←`/`→` frejm nazad/naprijed, `↑`/`↓` brže/sporije, `ESC` ili `Q` izlaz. Zatvaranje prozora tokom renderovanja prekida rad (već snimljeni frejmovi ostaju).

Od frejmova se može napraviti video pomoću [ffmpeg](https://ffmpeg.org/):

```
ffmpeg -framerate 24 -i output/frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p output/animation.mp4
```

### Kvalitet animacije

Šum (zrnca na slici) dolazi od premalo uzoraka po pikselu. Finalna scena ima samo jedno malo svjetlo, pa većina zraka ne pogodi svjetlo i slika je zrnasta.

| Opcija | Šta radi | Uticaj na vrijeme |
|---|---|---|
| `--spp` | **najvažnija**: više uzoraka po pikselu daje manje šuma | linearno (2× spp = 2× vrijeme) |
| `--width` | veća rezolucija, oštrija slika | kvadratno (2× širina = 4× vrijeme) |
| `--depth` | više odbijanja, svjetlije staklo i sjene | malo |

Šum opada sa korijenom iz spp: 4× više uzoraka daje upola manje šuma.

Procjena trajanja za 72 frejma (Apple M5, 1 nit, scena bez velike sfere magle; preračunato iz izmjerenih ~110 s za jednu sliku 400×400 sa 1000 spp i dubinom 20):

| Komanda | Po frejmu | Ukupno |
|---|---|---|
| `--width 200 --spp 50` | ~1,4 s | ~2 min |
| `--width 400 --spp 50` | ~5,5 s | ~7 min |
| `--width 400 --spp 250` | ~28 s | ~33 min |
| podrazumijevano (`--width 400 --spp 1000 --depth 20`) | ~110 s | ~2,2 h |

Savjeti:

- **Probaj kvalitet na jednom frejmu** prije dugog rendera: `--frames 1` snimi samo `frame_0000.png`.
- **Manje frejmova skraćuje vrijeme:** `--frames 48 --fps 16` daje isti krug kamere za 2/3 vremena, ali je kretanje malo manje glatko.
- **Dugi render bez prozora:** dodaj `--no-window`. Frejmovi se snimaju jedan po jedan, pa se prekidom ne gube već gotovi.

**Napomena:** samo `animation` može koristiti više niti (uz `--threads`) i ima zaseban generator slučajnih brojeva po niti (`RTW_MULTITHREADED` u `rtweekend.h`). `raytracer` je i dalje sekvencijalan i radi isto kao prije, pa mjerenja iz izvještaja ostaju uporediva.

## Interaktivni pregled s vremenskom akumulacijom (GLFW)

Program `interactive` prikazuje finalnu scenu u prozoru u kojem se kamera pomjera mišem ili tastaturom. Koristi **vremensku (progresivnu) akumulaciju** (temporal accumulation): svaki prolaz renderuje samo **1 uzorak po pikselu** i dodaje ga u bafer. Prozor prikazuje prosjek svih dosadašnjih prolaza, pa se slika pojavi nakon prvog prolaza i postepeno postaje čistija (šum opada kao 1/√N). Kad se kamera pomjeri, bafer se **ne briše cijeli**: stara slika se reprojektuje pomoću **motion vektora** (vidi ispod), a briše se samo onaj dio slike koji se previše pomjerio.

Program je **sekvencijalan**: sve radi na jednoj niti. Prozor se osvježava između redova slike, pa reaguje i dok traje prolaz.

Build je isti kao za animaciju (`cmake --build build/Release`). Pokretanje iz foldera `Project/`:

```
# Linux / macOS
./build/Release/interactive

# Windows
build\Release\interactive.exe
```

| Kontrola | Akcija |
|---|---|
| prevlačenje mišem / strelice | kamera kruži oko scene |
| `W` / `S` ili scroll | primicanje / udaljavanje |
| `V` | prebacivanje između slike i prikaza motion vektora zadnjeg pomjeranja |
| `R` | povratak na početni pogled |
| `P` | snimi trenutnu sliku u `output/accumulated_<spp>spp_XX.png` |
| `ESC` ili `Q` | izlaz |

U naslovu prozora piše koliko uzoraka ima najmanje konvergiran piksel, koliko je vremena prošlo od zadnjeg potpunog brisanja i koliko kvadranata (od 4) je zadržalo historiju pri zadnjem pomjeranju. Kad se dostigne `--max-spp`, renderovanje stane i program čeka sljedeći pokret.

| Opcija | Značenje | Podrazumijevano |
|---|---|---|
| `--width W` | širina = visina slike | 400 |
| `--depth D` | maksimalna dubina zrake | 20 |
| `--max-spp N` | zaustavi akumulaciju na N uzoraka | 1000 |
| `--clamp C` | ograniči svjetlinu svakog uzorka na C (vidi ispod) | 0 (isključeno) |
| `--keep-motion PX` | kvadrant čiji je prosječni motion vektor najviše PX piksela zadržava historiju | 3 |
| `--move-history N` | kvadrant koji se pomjerio više od praga zadrži reprojektovanu sliku s težinom samo N uzoraka, pa je novi uzorci postepeno zamijene (0 = obriši kvadrant) | 32 |
| `--history-cap N` | iz historije zadrži najviše N uzoraka po pikselu, pa novi uzorci brže zamijene stare | 0 (sve) |
| `--no-reproject` | briši cijeli bafer pri svakom pomjeranju (staro ponašanje, za poređenje) | — |
| `--move-test DEG` | uz `--no-window`: nakon akumulacije okreni kameru za DEG stepeni, reprojektuj, ispiši pomak po kvadrantima i snimi slike | — |
| `--out DIR` | folder za snimljene slike | `output` |
| `--no-window` | bez prozora: akumulira do `--max-spp` s početnog pogleda, ispiše vremena, snimi PNG i izađe | — |

### Reprojekcija pomoću motion vektora i odluka po kvadrantima

Za svaki piksel se pamti mali **G-buffer**: pozicija u svijetu prve površine koju pogodi zraka kroz centar piksela. Kad se kamera pomjeri:

1. Za svaki piksel **novog** pogleda ispali se jedna primarna zraka (bez odbijanja) i dobije pozicija P.
2. P se projektuje u **stari** pogled. Razlika nove i stare pozicije piksela je **motion vektor** tog piksela.
3. Stara akumulirana boja i broj uzoraka uzimaju se bilinearno sa stare pozicije, ali samo od susjeda koji su vidjeli istu površinu (G-buffer pozicije bliže od 1,5 % udaljenosti od kamere). Ako takvog susjeda nema, to je **disokluzija** (površina ranije nije bila vidljiva) ili je piksel došao izvan stare slike, pa kreće od nule.
4. Slika se dijeli na **4 kvadranta**. Za svaki se računa prosječna dužina motion vektora (samo pikseli koji vide površinu: pozadina je jednobojna, pa je njena historija uvijek tačna). Ako je pomak mali (≤ `--keep-motion`), kvadrant **zadržava** reprojektovanu sliku. Ako je veći, kvadrant se **ne briše**, nego zadrži reprojektovanu sliku s težinom samo 32 uzorka (`--move-history`), pa je novi uzorci postepeno zamijene i greške reprojekcije nestanu. Vrijednost 32 je izabrana mjerenjem: težina 8 je u prvim uzorcima davala veću grešku, a puna historija nakon 512 uzoraka ostavlja veću grešku od brisanja (vidi izvještaj za Checkpoint 4). Od nule kreću samo pikseli bez historije (crni rubovi). Sljedeći prolazi troše uzorke samo na piksele koji ih još trebaju (piksel s `--max-spp` uzoraka se preskače).

Reprojekcija je za 400×400 oko 21–31 ms na Apple M5 (160 000 primarnih zraka), dok je jedan prolaz s dubinom 20 oko 130 ms. Mjerenje s `--move-test` nakon 100 spp:

| okret kamere | gore lijevo | gore desno | dolje lijevo | dolje desno |
|---|---|---|---|---|
| 0,5° | 1,34 px | 1,92 px | 0,99 px | 1,28 px |
| 1° | 2,68 px | 3,85 px | 1,99 px | 2,57 px |
| 3° | 8,16 px | 11,64 px | 5,86 px | 7,82 px |

Historija se pronađe za 98–100 % piksela pri okretu od 1°, a za 92–100 % pri okretu od 3°. S pragom od 3 px okret od 1° samo gornjem desnom kvadrantu spusti težinu na 32 uzorka, a ostala tri zadržavaju svojih 100 spp. Prevlačenje mišem okreće kameru za 0,3° po pikselu pomjeraja miša, pa samo vrlo polagano prevlačenje ostaje ispod praga. Zato se kvadrant koji je prešao prag ne briše: u prvoj verziji, koja je takve kvadrante brisala, pri običnom pomjeranju kamere čitava slika se renderovala ispočetka.

```
./build/Release/interactive --no-window --max-spp 100 --move-test 1
```

Reprojekcija je tačna za difuzne površine. Kod metala i stakla boja zavisi od smjera gledanja, pa zadržana historija tu nije sasvim tačna. Zato postoji `--history-cap` koji ograniči koliko starih uzoraka ostaje.

**Clamp (ograničavanje svijetlih uzoraka):** rijetki, vrlo svijetli uzorci (npr. zraka koja se rasprši u magli i zatim pogodi malo svjetlo) prave svijetle tačkice koje se dugo ne usrednje. `--clamp C` svaki uzorak čija je najveća komponenta boje veća od C proporcionalno umanji na C. Šum se smanji, ali se gubi dio svjetlosti, pa je slika tamnija. Mjerenje na 300×300 i 300 spp (urađeno dok je scena još imala veliku sferu magle):

| `--clamp` | šum u tamnoj pozadini | šum na podu | prosječna svjetlina |
|---|---|---|---|
| 0 (isključeno) | 24,0 | 14,8 | 68,3 |
| 10 | 24,0 | 14,8 | 68,3 (nema efekta, svjetlo ima jačinu 7) |
| 3 | 16,3 | 10,9 | 54,7 |
| 1 | 9,7 | 6,3 | 37,8 |

`--clamp 3` smanjuje šum za oko 30 %, ali je slika oko 20 % tamnija. Najveći dio šuma u ovoj sceni ne dolazi od pojedinačnih tačkica nego od malog broja uzoraka koji pogode svjetlo, pa ga clamp ne može ukloniti bez potamnjenja. Za to bi trebalo uzorkovanje svjetla (light sampling).

Za mjerenje se koristi `--no-window`. Primjer s istim parametrima kao brza verzija scene 9 u `raytracer`-u:

```
./build/Release/interactive --no-window --width 400 --depth 4 --max-spp 250
```

Na Apple M5 (finalna scena bez velike sfere magle) prva slika (1 spp) se pojavi za oko 0,08 s, 50 spp nakon oko 3,2 s, a 250 spp nakon oko 16,2 s. `raytracer` za istu sliku (`final_scene(400, 250, 4)`) treba oko 13,7 s, ali prvu sliku daje tek na kraju. Akumulacija je ukupno nešto sporija jer se nakon svakog prolaza ponovo računa prikazana slika (prosjek i gama korekcija za svaki piksel).

## Odabir scene

Opcija `--scene N`:

| # | Scena |
|---|---|
| 1 | `bouncing_spheres` |
| 2 | `checkered_spheres` |
| 3 | `earth` |
| 4 | `perlin_spheres` |
| 5 | `quads` |
| 6 | `simple_light` |
| 7 | `cornell_box` |
| 8 | `cornell_smoke` |
| 9 | `final_scene` 800×800, 10000 uzoraka, dubina 40: visok kvalitet (traje vrlo dugo) |
| 10 | `final_scene` 400×400, 1000 uzoraka, dubina 20: podrazumijevano, oko 110 s na Apple M5 |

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
- **`src/parallel_render.h`** je jedino mjesto gdje se slika dijeli među nitima. `render_sequential` je urađen. `render_openmp` (osoba 2) i `render_threads` (osoba 3) su prazni i vraćaju `false`, a tada `raytracer` izlazi s kodom 3. **Oblik ovih funkcija se ne mijenja bez dogovora.**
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

| Računar | Arhitektura | SIMD | Napomena |
|---|---|---|---|
| Apple M5 (10 jezgri: 4 P + 6 E), macOS, Apple clang | ARM64 | NEON | OpenMP: `brew install libomp` (Apple clang ga nema) |
| AMD Ryzen AI 9 HX 370 | x86-64 | SSE4.2, AVX2, AVX-512 | |
| Intel Core i5-7200U (2 jezgre / 4 niti), MSVC | x86-64 | SSE4.2, AVX2 | MSVC: `/openmp` je OpenMP 2.0 (brojač petlje mora biti `int`, nema `collapse`); `/openmp:llvm` za noviji |
| Intel Core i5-1135G7 (4 jezgre / 8 niti) | x86-64 | SSE4.2, AVX2, AVX-512 | |

Zajednički SIMD skup za sva tri x86 računara je **AVX2** (sa SSE kao osnovom), a M5 ima samo
**NEON**. SIMD kod zato treba imati x86 granu (`<immintrin.h>`, radi i na MSVC-u), ARM granu
(`<arm_neon.h>`) i skalarnu rezervu. GCC/Clang vector extensions ne rade na MSVC-u.
Svako builda kod kod sebe; ne prenosite binarni fajl s `-march=native` na drugi računar.
