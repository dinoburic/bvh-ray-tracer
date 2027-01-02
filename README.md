# BVH Ray Tracer (C++)

Path tracer u C++-u, rađen prema knjizi _Ray Tracing: The Next Week_ (Peter Shirley, Trevor David Black, Steve Hollasch), u okviru predmeta Paralelni računarski sistemi (ETF Sarajevo, projekat P16). Projekat se fokusira na ubrzanje renderovanja: **BVH** (Bounding Volume Hierarchy), paralelizaciju sa **OpenMP**-om i **SIMD** testom presjeka zrake s kutijama.

![Finalna scena (scena 10), 400×400, 1000 uzoraka po pikselu, dubina 20](docs/slike/finalna_scena.png)

_Finalna scena (`--scene 10`) na kojoj su rađena sva mjerenja: pod od kutija, staklene i metalne sfere, sfera s Perlin teksturom, Zemlja (`earthmap.jpg`), plava staklena sfera s maglom unutra, oblak malih sfera i jedno svjetlo._

**📄 Finalni izvještaj:** [`docs/finalni izvjestaj/Finalni Izvjestaj - BVH Ray Tracer.pdf`](<docs/finalni izvjestaj/Finalni Izvjestaj - BVH Ray Tracer.pdf>): pregled cijelog projekta, najbolja paralelna i SIMD verzija, mjerenja i objašnjenja.

**Brzi start (Windows, Visual Studio):** iz foldera `Project/` pokrenuti `cmake -B build`, zatim `cmake --build build --config Release`, pa `build\Release\raytracer.exe --mode openmp --threads 0 --spp 100 --out output\slika.ppm`. Detalji su u odjeljku [Build](#build).

## Sadržaj

- [Šta je urađeno](#šta-je-urađeno)
- [Najvažniji rezultati](#najvažniji-rezultati)
- [Build](#build) ([Windows](#windows-visual-studio--msvc) · [macOS](#macos-apple-clang--homebrew-libomp) · [Linux](#linux))
- [Pokretanje: `raytracer`](#pokretanje-raytracer)
- [OpenMP: niti i raspored](#openmp-niti-i-raspored)
- [SIMD: BVH4](#simd-bvh4)
- [Interaktivni pregled (`interactive`)](#interaktivni-pregled-interactive)
- [Animacija (`animation`)](#animacija-animation)
- [Neon Coast: scena za GPU fazu](#neon-coast-scena-za-gpu-fazu)
- [Prolaz kroz scenu (`walkthrough`)](#prolaz-kroz-scenu-walkthrough)
- [GPU verzija (OpenCL)](#gpu-verzija-opencl)
- [Mjerenje performansi](#mjerenje-performansi)
- [Struktura projekta](#struktura-projekta)
- [Mogućnosti renderera](#mogućnosti-renderera)

## Šta je urađeno

Projekat je rađen u pet faza (checkpointa) i završen finalnim izvještajem, a zatim je počela GPU faza (Checkpoint 6: nova scena, kretanje kroz scenu i prva GPU verzija). Svi izvještaji (PDF i izvorni Markdown/Word) su u folderu [`docs/`](docs/).

| Faza | Šta je urađeno |
| ---- | -------------- |
| **Checkpoint 1** | Pregled naučnih radova o BVH-u i paralelnom praćenju zraka (Embree, PLOC, paralelna izgradnja BVH-a, ...). |
| **Checkpoint 2** | Sekvencijalna implementacija prema knjizi: materijali, teksture, kvadri, instance, volumeni, `aabb` i binarni BVH, 9 scena. |
| **Checkpoint 3** | Animacija kamere u **GLFW** prozoru, interaktivni pregled s vremenskom (progresivnom) akumulacijom, profilisanje (Apple Instruments, AMD uProf), `--clamp`, izbacivanje velike sfere magle. |
| **Checkpoint 4** | Reprojekcija akumulirane slike pomoću **motion vektora** i odluka po kvadrantima; zajednički temelj za paralelizaciju (generator slučajnih brojeva po niti, sjeme po redu, pa paralelna slika mora biti **bit po bit ista** kao sekvencijalna); prva **OpenMP** verzija; prvi (neuspješni) SIMD test kutije. |
| **Checkpoint 5** | Ručna paralelizacija sa `std::thread` i poređenje s OpenMP-om (OpenMP je jednako brz, pa je zadržan samo on); popravka OpenMP verzije `interactive`-a (jedna paralelna petlja po prolazu); mjerenje 13 OpenMP rasporeda; analiza zašto efikasnost pada s brojem niti; **BVH4 sa AVX2 SIMD** testom 4 kutije odjednom; skripte za mjerenje. |
| **Finalni izvještaj** | Pregled svih faza, najbolja paralelna verzija (OpenMP po redovima, mali komadi posla) i najbolja vektorizacija (BVH4 + AVX2), ukupno ubrzanje i zašto ubrzanje nije linearno (`docs/finalni izvjestaj/`). |
| **Checkpoint 6** | Priprema za GPU: nova scena Neon Coast (scene 11 i 12, generisana kodom), novi **path tracer** s direktnim uzorkovanjem sunca i neona (RIS preko mreže svjetala), program **`walkthrough`** za kretanje kroz scenu u realnom vremenu na CPU-u (reprojekcija, denoiser, puna geometrija pri kretanju, prikaz od 60 Hz) i mjerenje OpenMP ubrzanja jednog frejma; **naivna GPU verzija** statične slike u OpenCL-u (`--mode gpu`) s provjerom geometrije i statističkom provjerom ispravnosti (`docs/checkpoint 6/`); GPU način interaktivnog pregleda (`interactive --mode gpu`). |

## Najvažniji rezultati

Sve slike paralelnih i SIMD verzija su **bit po bit iste** kao sekvencijalna (`image_check = identical` u CSV-ovima).

**Ukupno ubrzanje u odnosu na sekvencijalnu verziju** (jedna nit, binarni BVH, bez SIMD-a; finalna scena 400×400, 100 spp, dubina 20):

| Šta je uključeno | Intel i5-1135G7 | Apple M5 |
| ---------------- | --------------: | -------: |
| sekvencijalno (osnova) | 29,77 s | 11,38 s |
| samo SIMD (BVH4 + AVX2, 1 nit) | **1,47×** | — (nema AVX2) |
| samo OpenMP (binarni BVH) | 3,21× (8 niti) | 5,31× (10 niti) |
| BVH4 + OpenMP | 3,74× (8 niti) | **6,28×** (10 niti, 1,81 s) |
| **BVH4 + AVX2 SIMD + OpenMP** | **4,41×** (8 niti, 6,75 s) | — |

Sam BVH (u odnosu na provjeru svih objekata bez BVH-a) skraćuje renderovanje finalne scene oko 38 puta (finalni izvještaj).

**OpenMP, finalna scena 400×400, 100 spp, dubina 20, raspored `dynamic,1`:**

| Niti | Apple M5 (4 P + 6 E jezgri) | Intel i5-1135G7 (4 jezgre / 8 niti) |
| ---: | --------------------------- | ----------------------------------- |
| 1 | 0,99× (sekvencijalno 11,38 s) | 1,00× (sekvencijalno 30,92 s) |
| 2 | 1,83× | 1,76× |
| 4 | 3,05× | 2,51× |
| 8 | 4,72× | **3,59×** (8,62 s) |
| 10 | **5,31×** (2,14 s) | — |

**Raspored posla je bitan.** Redovi slike traju od ~1 ms (pozadina) do ~82 ms (pod, staklo, magla). `static` (jedan blok redova po niti) zato daje jednoj niti najskuplji dio slike, pa ostale čekaju:

| Raspored (raytracer, 400×400, 50 spp, dubina 10) | Apple M5, 10 niti | i5-1135G7, 8 niti |
| ------------------------------------------------ | ----------------- | ----------------- |
| `static` | 3,12× | 2,76× |
| `static,1` (kružno, red po red) | **5,22×** | **4,07×** |
| `dynamic,1` | 4,79× | 4,00× |

**SIMD (BVH4 sa AVX2), i5-1135G7, 400×400, 100 spp, dubina 20:**

| | Binarni BVH (skalarno) | BVH4 (skalarno) | BVH4 + AVX2 SIMD | Ukupno ubrzanje |
| --- | ---: | ---: | ---: | ---: |
| sekvencijalno | 29,77 s | 23,43 s | 20,29 s | **1,47×** |
| 1 nit | 33,10 s | 24,21 s | 20,08 s | **1,65×** |
| 8 niti | 9,28 s | 7,95 s | 6,75 s | **1,38×** |

Nova struktura (BVH4) donosi 1,17–1,37×, a SIMD na to još 1,15–1,21×. Na Apple M5 (bez AVX2) sam BVH4 daje 1,13–1,18×. Detalji, objašnjenja i CSV fajlovi su u izvještaju za Checkpoint 5 (`docs/checkpoint 5/`) i u folderu `Project/benchmarks/results/`.

## Build

Sve komande se pokreću iz foldera **`Project/`**. Potrebni su CMake (≥ 3.14) i C++ kompajler. GLFW (za `animation` i `interactive`) CMake sam preuzme pri prvom `cmake -B ...` ako nije instaliran (potreban je internet). Build pravi četiri programa: `raytracer`, `interactive`, `animation` i `walkthrough`.

Pri konfigurisanju CMake ispiše šta je uključeno; provjeri ove redove:

```
-- AVX2: ON              (OFF na Apple M5 / ARM, vidi SIMD)
-- OpenMP found: enabled
```

### Windows (Visual Studio / MSVC)

Potreban je Visual Studio s "Desktop development with C++" (uključuje CMake i OpenMP). U **Developer Command Prompt**-u ili običnom `cmd`-u:

```
cd Project
cmake -B build
cmake --build build --config Release
```

Programi su u `build\Release\` (`raytracer.exe`, `interactive.exe`, `animation.exe`, `walkthrough.exe`). Na x86-64 se AVX2 (`/arch:AVX2`) uključuje sam.

### macOS (Apple clang + Homebrew libomp)

Apple clang nema svoj OpenMP, pa treba instalirati `libomp` (jednom). CMake ga sam pronađe preko Homebrew-a:

```
brew install libomp        # obavezno za OpenMP
brew install glfw          # nije obavezno, inače ga CMake preuzme sam

cd Project
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

Programi su u `build/Release/`. Ako u izlazu CMake-a piše `OpenMP not found`, `libomp` nije instaliran ili je build folder napravljen prije instalacije: obriši ga (`rm -rf build/Release`) i ponovi obje komande. Apple M5 je ARM, pa nema AVX2: `--bvh bvh4-simd` tu nije dostupan (`binary` i `bvh4` rade).

### Linux

```
cd Project
cmake -B build/Release -DCMAKE_BUILD_TYPE=Release
cmake --build build/Release
```

GCC i clang imaju OpenMP (za clang može trebati paket `libomp-dev`).

**Napomene:** `cmake -B ...` treba ponoviti samo kad se mijenja `CMakeLists.txt`; nakon izmjene koda dovoljna je druga komanda. Uvijek koristi **Release** build, Debug je višestruko sporiji.

## Pokretanje: `raytracer`

Iz foldera `Project/` (tekstura `images/earthmap.jpg` se traži u `images/` i u roditeljskim folderima, pa radi i iz `build\Release`). Folder za sliku (npr. `output`) program napravi sam.

```
# Windows (cmd ili PowerShell)
build\Release\raytracer.exe --out output\image.ppm

# macOS / Linux
./build/Release/raytracer --out output/image.ppm
```

Bez opcija se renderuje finalna scena 400×400, 1000 uzoraka, dubina 20, na jednoj niti (oko 110 s na Apple M5). Brža probna verzija: `--spp 100` (oko 11 s), ili s više niti (ispod).

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--scene N` | scena, vidi tabelu ispod | 10 |
| `--width W` / `--spp N` / `--depth D` | širina (= visina), uzorci po pikselu, dubina zrake | vrijednosti scene |
| `--mode M` | `sequential`, `openmp` ili `gpu` (samo scene 11 i 12, vidi [GPU verzija](#gpu-verzija-opencl)) | `sequential` |
| `--threads T` | broj OpenMP niti, 0 = sve logičke jezgre | 1 |
| `--bvh B` | `binary`, `bvh4` ili `bvh4-simd`, vidi [SIMD](#simd-bvh4) | `binary` |
| `--seed S` | sjeme slučajnih brojeva uzoraka (scena ostaje ista) | 0 |
| `--out FILE` | PPM u datoteku; `-` = standardni izlaz, `none` = bez slike | `-` |
| `--save-linear FILE` | i slika prije obrade, u `float`-ovima (PFM), za poređenje slika | |
| `--gpu-group`, `--gpu-batch`, `--gpu-check` | opcije GPU načina, vidi [GPU verzija](#gpu-verzija-opencl) | |

Na kraju se ispiše vrijeme renderovanja (bez izgradnje scene i BVH-a) i red `RESULT ...` za skripte. PPM se otvara npr. u GIMP-u, IrfanView-u, Preview-u (macOS) ili [ImageMagick](https://imagemagick.org/)-u.

| # | Scena |
| --- | ----- |
| 1 | `bouncing_spheres` (motion blur je izbačen iz koda, pa sfere stoje) |
| 2 | `checkered_spheres` |
| 3 | `earth` |
| 4 | `perlin_spheres` |
| 5 | `quads` |
| 6 | `simple_light` |
| 7 | `cornell_box` |
| 8 | `cornell_smoke` |
| 9 | `final_scene` 800×800, 10000 uzoraka, dubina 40 (visok kvalitet, traje vrlo dugo) |
| 10 | `final_scene` 400×400, 1000 uzoraka, dubina 20 (podrazumijevano) |
| 11 | `neon_coast` 1280×720, 256 uzoraka, dubina 10, vidi [Neon Coast](#neon-coast-scena-za-gpu-fazu) |
| 12 | `neon_coast` 1920×1080, 1024 uzorka, dubina 12 (visok kvalitet, za GPU fazu) |

Scene 3, 9 i 10 koriste `images/earthmap.jpg`. Kod scena 11 i 12 `--width` zadaje širinu, a visina je 9/16 širine.

## OpenMP: niti i raspored

`--mode openmp` dijeli **redove slike** među nitima jednom petljom `#pragma omp parallel for schedule(runtime)`. Raspored se bira varijablom okruženja `OMP_SCHEDULE` (npr. `static,1`, `guided,1`). **Ako varijabla nije postavljena, program koristi `dynamic,1`**, jer je `static` (jedan blok redova po niti, podrazumijevan u OpenMP-u) ovdje znatno sporiji (vidi [Najvažniji rezultati](#najvažniji-rezultati)).

```
# Windows (cmd ili PowerShell): sve logičke jezgre, raspored dynamic,1
build\Release\raytracer.exe --mode openmp --threads 0 --spp 100 --out output\openmp.ppm
build\Release\raytracer.exe --mode sequential --spp 100 --out output\seq.ppm

# Windows, drugi raspored: cmd
set OMP_SCHEDULE=static,1
# Windows, drugi raspored: PowerShell
$env:OMP_SCHEDULE="static,1"

# macOS / Linux
./build/Release/raytracer --mode openmp --threads 0 --spp 100 --out output/openmp.ppm
OMP_SCHEDULE=static,1 ./build/Release/raytracer --mode openmp --threads 0 --spp 100 --out output/openmp.ppm
```

Svaki red ima svoje sjeme slučajnih brojeva, pa je slika ista za svaki broj niti i svaki raspored, i ista kao `--mode sequential`. To se može provjeriti hešom (`certutil -hashfile output\openmp.ppm SHA256` i `certutil -hashfile output\seq.ppm SHA256` na Windowsu, `shasum -a 256 output/*.ppm` na macOS-u).

`interactive` koristi OpenMP podrazumijevano (`--mode openmp`) i raspored `dynamic,1` ako `OMP_SCHEDULE` nije postavljen; broj niti se bira sa `OMP_NUM_THREADS`.

Ručna verzija sa `std::thread` (statička, dinamička i guided podjela, po redovima i po pločicama) je napravljena, izmjerena i uklonjena: OpenMP je bio jednako brz ili brži, a podjela po pločicama sporija od podjele po redovima. Rezultati su u `Project/benchmarks/results/*_omp-vs-threads*.csv` i `*_threads-schedules_*.csv`, a obrazloženje u izvještaju za Checkpoint 5.

## SIMD: BVH4

`src/bvh4.h` sadrži BVH sa **4 djeteta po čvoru**. Kutije 4 djeteta su zapisane po osama (`lo[x][0..3]`, `lo[y][0..3]`, ...), pa jedan AVX2 registar (4 `double` vrijednosti) drži istu osu sve 4 kutije i **jedna zraka se testira protiv 4 kutije jednom instrukcijom**. Stablo je oko dvaput pliće, čvorovi su u jednom nizu (bez `shared_ptr` i virtualnog poziva po čvoru), a djeca se obilaze od bližeg ka daljem.

| `--bvh` | Šta je |
| ------- | ------ |
| `binary` | stari binarni BVH (`bvh.h`), osnova za poređenje (podrazumijevano) |
| `bvh4` | BVH4, 4 kutije se testiraju jedna za drugom (skalarno) |
| `bvh4-simd` | isto stablo i isti obilazak, 4 kutije jednom AVX2 instrukcijom (samo x86-64) |

`binary` → `bvh4` mjeri dobitak od strukture, a `bvh4` → `bvh4-simd` dobitak samo od SIMD-a. Sve tri varijante daju bit po bit istu sliku.

**Pokretanje (Windows / x86-64, AVX2 je uključen sam):**

```
build\Release\raytracer.exe --spp 100 --bvh binary    --out output\binary.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4      --out output\bvh4.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4-simd --out output\bvh4simd.ppm
build\Release\raytracer.exe --spp 100 --bvh bvh4-simd --mode openmp --threads 0 --out output\bvh4simd_omp.ppm
```

Na macOS-u / Linuxu isto, sa `./build/Release/raytracer`. `interactive` prima istu opciju (`--bvh bvh4-simd`).

**AVX2 u buildu:** CMake opcija `ENABLE_AVX2` je uključena na x86-64 (`/arch:AVX2` na MSVC-u, `-mavx2 -mfma` na GCC/clangu), a isključena na ARM-u. Bez AVX2 `--bvh bvh4-simd` javi grešku i izađe s kodom 3. Build bez AVX2 na x86: `cmake -B build -DENABLE_AVX2=OFF`. Na Apple M5 (ARM) nema AVX2, a NEON verzija nije napravljena, pa se tu može porediti samo `binary` i `bvh4`.

Raniji pokušaj (`aabb::hit_simd`, jedna zraka protiv jedne kutije, ose x, y, z u registru) je uklonjen: koristio je 3 od 4 mjesta registra, a pakovanje i horizontalni min/max su koštali više nego što je ušteđeno (oko 8–11 % sporiji od skalarnog).

## Interaktivni pregled (`interactive`)

Prikazuje finalnu scenu (ili Neon Coast sa `--scene 11`, vidi [ispod](#neon-coast-scena-za-gpu-fazu)) u prozoru u kojem se kamera pomjera mišem ili tastaturom. Svaki prolaz renderuje **1 uzorak po pikselu** i dodaje ga u bafer (vremenska akumulacija), pa se slika pojavi odmah i postepeno postaje čistija. Kad se kamera pomjeri, stara slika se **reprojektuje pomoću motion vektora**, a briše se samo dio slike koji nema historiju.

```
# Windows
build\Release\interactive.exe

# macOS / Linux
./build/Release/interactive
```

| Kontrola | Akcija |
| -------- | ------ |
| prevlačenje mišem / strelice | kamera kruži oko scene |
| `W` / `S` ili scroll | primicanje / udaljavanje |
| `V` | prebacivanje između slike i prikaza motion vektora |
| `R` | povratak na početni pogled |
| `F` | prebacivanje između prozora i cijelog ekrana (rezolucija slike ostaje ista) |
| `P` | snimi trenutnu sliku u `output/accumulated_<spp>spp_XX.png` |
| `ESC` ili `Q` | izlaz |

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--scene N` | `10` = finalna scena, `11` = Neon Coast (16:9) | 10 |
| `--fullscreen` | prozor preko cijelog ekrana; slika dobija oblik ekrana i njegovu rezoluciju (u tačkama ekrana, na Retini pola fizičkih piksela), osim ako je zadat `--width` | — |
| `--width W` / `--depth D` | širina slike, maksimalna dubina zrake | 400 / 20 (Neon Coast: 640 / 10) |
| `--max-spp N` | zaustavi akumulaciju na N uzoraka | 1000 |
| `--mode M` | `openmp`, `sequential` ili `gpu` (samo Neon Coast, vidi [Interaktivni pregled na GPU-u](#interaktivni-pregled-na-gpu-u)) | `openmp` ako postoji |
| `--gpu-band-ms MS` | (`gpu`) prolaz se pokreće u trakama redova od oko MS ms; 0 = cijela slika odjednom | `1000 / --refresh-hz`, bez prozora 0 |
| `--bvh B` | `binary`, `bvh4` ili `bvh4-simd` | `binary` |
| `--refresh-hz N` | koliko puta u sekundi se prozor najviše osvježava | 30 |
| `--clamp C` | ograniči svjetlinu svakog uzorka na C (manje svijetlih tačkica, tamnija slika) | 0 (isključeno) |
| `--keep-motion PX` | kvadrant s prosječnim pomakom do PX piksela zadržava punu historiju | 3 |
| `--move-history N` | kvadrant s većim pomakom zadrži reprojektovanu sliku s težinom N uzoraka | 32 |
| `--history-cap N` | iz historije zadrži najviše N uzoraka po pikselu | 0 (sve) |
| `--no-reproject` | briši cijeli bafer pri svakom pomjeranju (za poređenje) | — |
| `--move-test DEG` | uz `--no-window`: okreni kameru za DEG stepeni, reprojektuj i ispiši pomak po kvadrantima | — |
| `--no-window` | bez prozora: akumulira do `--max-spp`, ispiše vremena, snimi PNG i izađe | — |
| `--out DIR` | folder za snimljene slike | `output` |

Kako radi paralelizacija: cijeli prolaz je **jedan** `#pragma omp parallel for`, pa se niti sreću samo na kraju prolaza. OpenMP nit 0 je glavna nit i nakon svakog svog reda opslužuje prozor (GLFW i OpenGL smiju samo iz glavne niti). Pomjeranje kamere usred prolaza zaustavi prolaz, uradi reprojekciju i pokrene novi. U GPU načinu (`--mode gpu`, Neon Coast) uzorke računa grafička kartica, u trakama redova između kojih glavna nit opslužuje prozor (vidi [Interaktivni pregled na GPU-u](#interaktivni-pregled-na-gpu-u)). Reprojekcija za 400×400 traje oko 21–31 ms na Apple M5, a jedan prolaz s dubinom 20 oko 130 ms (sekvencijalno). Detalji reprojekcije su u izvještaju za Checkpoint 4.

## Animacija (`animation`)

Snima finalnu scenu iz više uglova: kamera obilazi scenu po zatvorenoj putanji, za svaku poziciju se renderuje jedan frejm i snimi kao `output/frames/frame_XXXX.png`. U GLFW prozoru se vidi kako se frejm iscrtava, a na kraju se frejmovi puštaju u petlji.

```
# Windows
build\Release\animation.exe --frames 36 --width 200 --spp 20      # brzi pregled (~pola minute)

# macOS / Linux
./build/Release/animation --frames 36 --width 200 --spp 20
```

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--frames N` | broj frejmova za jedan krug kamere | 72 |
| `--width W` / `--spp S` / `--depth D` | veličina, uzorci, dubina | 400 / 1000 / 20 |
| `--fps F` | brzina reprodukcije | 24 |
| `--threads T` | broj niti (0 = sva jezgra) | 1 |
| `--out DIR` | folder za PNG frejmove | `output/frames` |
| `--no-window` | samo renderuje PNG frejmove, bez prozora | — |

Tasteri: `SPACE` pauza, `←`/`→` frejm nazad/naprijed, `↑`/`↓` brže/sporije, `ESC` ili `Q` izlaz. Video od frejmova: `ffmpeg -framerate 24 -i output/frames/frame_%04d.png -c:v libx264 -pix_fmt yuv420p output/animation.mp4`. Podrazumijevanih 72 frejma s 1000 spp traje oko 2 h na jednoj niti; za probu kvaliteta koristi `--frames 1`.

## Neon Coast: scena za GPU fazu

Za narednu fazu (paralelizacija na GPU) napravljena je nova, mnogo zahtjevnija scena (`--scene 11` i `--scene 12`): obalni bulevar u zlatnom satu, odmah nakon ljetne kiše. Sunce zalazi između palmi, pastelni Art Deco hoteli imaju neonske natpise, a mokri asfalt i lokve odražavaju sve oko sebe. Scena je originalna (svi oblici, nazivi i boje su naši) i cijela je generisana kodom, bez učitavanja modela. Scena radi na CPU-u (sekvencijalno i sa OpenMP-om, `--bvh binary` ili `bvh4`) i na GPU-u (`--mode gpu`, vidi [GPU verzija (OpenCL)](#gpu-verzija-opencl)).

![Neon Coast (scena 12), 1920×1080, 1024 uzorka po pikselu](docs/slike/neon_coast.png)

| Dio scene | Kako je napravljen |
| --------- | ------------------ |
| Hoteli | dva stila: klasični (mreža prozora, sjenila iznad prozora, stepenasti parapet) i *streamline* (zaobljen ugao, trakasti prozori i neon koji prate krivinu, okrugli toranj s neonskim prstenovima); tende, vertikalni natpisi, natpisi na krovu, staklene ograde balkona |
| Izlozi i prozori | *interior mapping* (tehnika iz igara): iza ravnog stakla se analitički računa zamišljena soba (zidovi, pod, plafon, lampa, police s robom, pult, krevet, zavjese), pa sobe imaju dubinu i paralaksu bez dodatne geometrije |
| Neon | oko 3200 svijetlećih cijevi (kapsule); slova su iz vlastitog fonta od linija i lukova |
| Palme | savijeno deblo (cijev od trouglova), 12–18 grana od stotina listića koji propuštaju svjetlo, kokosi |
| Automobili | karoserija napravljena iz poprečnih presjeka (glatka mreža trouglova) s udubljenjima za točkove i bočnim usisnikom; lak sa slojem laka (*clear coat*), staklo, gume, hromirane felge, kočioni diskovi, LED svjetla koja prate karoseriju, retrovizori s ogledalom, podsvjetljenje |
| Refleksije | mokri asfalt s lokvama, dva nebodera sa staklenom fasadom (jedan okrugli), izlozi, hromirana skulptura od sfera, aluminijska *diner* prikolica, felge, mokri pijesak, more s talasima |
| Ulica | semafori na lukovima iznad raskrsnica, staklena autobuska stanica sa svijetlećim posterom, ulične lampe, svjetla u dnu palmi, hidranti, parking-metri, klupe, kućice spasilaca, suncobrani, jedrilice |
| Nebo | proceduralni zalazak: gradijent, sjaj oko sunca, oblaci od šuma, izmaglica i sunčevi zraci |

U BVH-u je oko 690.000 trouglova, 16.000 kapsula, 3.700 četverouglova i 600 sfera. 3229 neonskih cijevi se uzorkuju kao svjetla (6766 komada, jer se duge cijevi dijele na komade do 0,6 m).

**Kako se renderuje.** Za ove dvije scene koristi se novi path tracer (`src/path_tracer.h`); stare scene (1–10) idu starim putem i daju bit po bit iste slike kao prije.

- Sunce i neon se uzorkuju direktno (*next event estimation*) na difuznim površinama i na mutnim odsjajima (mokri asfalt, hrapavi metal), čija je gustina smjerova poznata u zatvorenom obliku.
- Jedna od hiljada cijevi se bira pomoću RIS-a (ideja iz ReSTIR-a) i prostorne mreže svjetala: svaka ćelija od 4 m čuva 192 najvažnije cijevi (`src/lights.h`).
- Odsjaji su mikrofacetni, pa se na mokrom asfaltu odsjaj sunca i neona izdužuje u vertikalne trake, kao na pravoj mokroj ulici. Asfalt koristi GGX raspodjelu mikrofaseta (sjaj se mekano gasi umjesto da ima oštru ivicu) i blage neravnine. Odsjaj sunca u vlažnom asfaltu je umjetnički prigušen (`sun_lobe_scale`), da ostane topao sjaj, a ne bijeli stub; oštri odsjaji sunca u lokvama i na autima nisu dirani.
- Izmaglica i sunčevi zraci su jednostruko raspršenje sunčeve svjetlosti u zraku.
- Na kraju slijedi obrada kao u igrama (`src/postprocess.h`): ekspozicija, *bloom*, ACES tone mapping, kontrast, toniranje sjena i svjetla, vinjeta.

| Scena | Rezolucija | Uzorci | Dubina | Vrijeme (Apple M5, 10 niti, BVH4) |
| ----- | ---------- | -----: | -----: | --------------------------------: |
| 11 | 1280×720 | 256 | 10 | 583,4 s (9 min 43 s) |
| 12 | 1920×1080 | 1024 | 12 | 4942,5 s (82 min 23 s) |

```
# Windows (cmd ili PowerShell)
build\Release\raytracer.exe --scene 11 --mode openmp --threads 0 --bvh bvh4 --out output\neon_coast.ppm

# macOS / Linux
./build/Release/raytracer --scene 11 --mode openmp --threads 0 --bvh bvh4 --out output/neon_coast.ppm
```

Za brzi pregled: `--width 640 --spp 16` (nekoliko sekundi).

**Interaktivno.** Scena se može gledati i u `interactive` prozoru (GLFW), gdje se slika postepeno čisti (1 uzorak po pikselu po prolazu, reprojekcija pri pomjeranju kamere):

```
# Windows
build\Release\interactive.exe --scene 11 --bvh bvh4

# macOS / Linux
./build/Release/interactive --scene 11 --bvh bvh4

# preko cijelog ekrana, u rezoluciji ekrana
./build/Release/interactive --scene 11 --bvh bvh4 --fullscreen

# uzorci na GPU-u (OpenCL)
./build/Release/interactive --scene 11 --mode gpu --fullscreen
```

Kamera kruži oko tačke u fokusu (kod crvenog auta) i ne spušta se ispod 0,4 m. U `interactive` i `walkthrough` programu scena ima i dio grada koji statična kamera ne vidi (vidi [Prolaz kroz scenu](#prolaz-kroz-scenu-walkthrough)). Slika se prikazuje s istom obradom kao statična slika (ekspozicija, kontrast, ACES, toniranje, vinjeta), ali bez *bloom*-a, jer on traži cijelu sliku. Bez dubinske oštrine, jer reprojekcija treba tačne pogotke kroz centar piksela. Na Apple M5 (10 niti) jedan prolaz traje oko 0,5 s na 640×360 i oko 2,5 s na 1470×826, pa preko cijelog ekrana (1470×956 na ovom MacBooku) treba nekoliko prolaza, tj. desetak sekundi, za prvu upotrebljivu sliku. Na GPU-u (`--mode gpu`) prolaz na 1470×826 traje oko 1,4 s (vidi [Interaktivni pregled na GPU-u](#interaktivni-pregled-na-gpu-u)). Paralelna slika je i ovdje bit po bit ista kao sekvencijalna. Između `--bvh binary` i `bvh4` se kod ove scene razlikuje oko 1% piksela: kada zraka pogodi tačno zajedničku ivicu dva trougla, oba daju isto `t`, pa redoslijed obilaska odlučuje koji se uzima. Od tog mjesta se niz slučajnih brojeva u tom redu razlikuje, pa je šum drugačiji, a slika je statistički ista.

## Prolaz kroz scenu (`walkthrough`)

`walkthrough` je slobodno kretanje kroz Neon Coast u realnom vremenu, uz potpuni *path tracing* na CPU-u (OpenMP). Kamerom se upravlja kao u igrama (WASD i miš). Dok se kamera kreće, geometrija (ivice, natpisi, teksture, neon) je u punoj rezoluciji, a osvjetljenje se računa na pola rezolucije i zato je mekše. Kad kamera stane, slika se za nekoliko sekundi očisti do pune kvalitete.

![Walkthrough: raskrsnica noću (pogled 6), 960×540, nakon 45 s mirovanja (54 uzorka po pikselu), s HUD-om](docs/slike/walkthrough.png)

```
# Windows
build\Release\walkthrough.exe
build\Release\walkthrough.exe --fullscreen
build\Release\walkthrough.exe --tour --night

# macOS / Linux
./build/Release/walkthrough
./build/Release/walkthrough --fullscreen
./build/Release/walkthrough --tour --night
```

| Taster | Šta radi | Taster | Šta radi |
| ------ | -------- | ------ | -------- |
| W A S D | kretanje | povlačenje mišem | okretanje |
| Space / E | gore | desni klik | miš zarobljen (okretanje bez klika) / oslobođen |
| Q / C | dolje | strelice | okretanje |
| Shift | brže (×5) | točkić | zum (vidno polje) |
| Alt | sporije (×0,25) | + / − | brzina kretanja |
| 1–9 | prelet do sačuvanog pogleda | T | filmska tura |
| N | zlatni sat ↔ noć (prelaz 5 s) | O | foto režim (dubinska oštrina, autofokus) |
| [ / ] | otvor blende | G | denoiser uključen / isključen |
| P | screenshot (PNG u `output/`) | F | preko cijelog ekrana |
| U | HUD uključen / isključen | R | nazad na početak |
| L | pri kretanju: puna geometrija / sve na pola rezolucije | H | pomoć |
| ESC | oslobodi miš, pa izlaz | | |

| Opcija | Značenje |
| ------ | -------- |
| `--width W` | širina slike u mirovanju (podrazumijevano 960); pri kretanju pola |
| `--fullscreen` | preko cijelog ekrana, slika u omjeru ekrana |
| `--view N` / `--pose X,Y,Z,YAW,PITCH[,FOV]` | početni pogled (1–9) ili tačna poza (HUD ispisuje trenutnu) |
| `--night`, `--tour` | počni noću; počni filmsku turu |
| `--depth D` / `--move-depth D` | dužina putanje u mirovanju (10) / pri kretanju (4) |
| `--max-spp N` | koliko uzoraka po pikselu najviše (1024) |
| `--half-res-moving` | pri kretanju sve na pola rezolucije, i geometrija (stari način; taster L) |
| `--mode M` | `openmp` (podrazumijevano) ili `sequential` |
| `--bvh B` | `binary`, `bvh4` (podrazumijevano) ili `bvh4-simd` |
| `--no-window --view N --spp S` | renderuj pogled N sa S uzoraka u PNG (i očišćenu verziju) |
| `--bench [--frames F] [--save-frames]` | vremenski izmjeren let po turi, bez prozora |
| `--quit-after S` | izađi nakon S sekundi, sačuvaj sliku, ispiši fps (za testove) |

**Kako radi.** Na Apple M5 (10 niti) jedan uzorak po pikselu za 480×270 s dubinom 4 traje oko 160 ms. Da bi kretanje bilo tečno, kombinuje se nekoliko tehnika iz modernih igara s *ray tracingom*:

- **Dva režima.** Pri kretanju se osvjetljenje računa na pola rezolucije s kraćim putanjama (dubina 4), i samo za dio piksela po frejmu (svi, pola ili četvrtina), prema tome koliko je prethodni frejm trajao. U mirovanju se sve računa u punoj rezoluciji s dubinom 10, a uzorci se sabiraju do 1024 po pikselu.
- **Puna geometrija pri kretanju.** Primarne zrake su jeftine, pa se G-buffer svakog frejma računa u punoj rezoluciji. G-buffer na pola rezolucije se uzima iz njega: kamera na pola rezolucije ima centre piksela pomjerene za četvrtinu piksela, pa piksel (i, j) gleda tačno kroz piksel (2i+1, 2j+1) pune rezolucije. Osvjetljenje sa pola rezolucije se zatim vraća na punu zajedničkim bilateralnim filtrom (*joint bilateral upsampling*): svaki piksel uzima susjede s iste površine (nebo/površina, normala, udaljenost od ravni, boja), a detalj teksture dobija iz omjera svoje boje i interpolirane. Ono što primarna zraka vidi direktno (neon, osvijetljeni prozori, sobe iza stakla, nebo, izmaglica ispred površine) uzima se tačno iz pune rezolucije, kao u `trace_path`. Interpolira se samo ostatak svjetla. Zato se novi dijelovi kadra pri kretanju odmah pojavljuju oštri, a samo je meko osvjetljenje na pola rezolucije.
- **Reprojekcija.** Za svaki frejm se prvo bacaju primarne zrake (G-buffer: pozicija, normala, udaljenost, boja površine). Uzorci iz prethodnog frejma se prenose u novi piksel ako pogađa istu površinu (provjera udaljenosti i normale). Tako se šum ne vraća pri svakom pomaku. Pri kretanju se pamti najviše 6 frejmova, da slika ne kasni za kamerom.
- **Denoiser.** Filtar u stilu SVGF-a: 4 prolaza à-trous filtra 3×3, vođen varijansom svjetline, normalama, udaljenošću od ravni i bojom površine. Ivice i teksture ostaju oštre, a šum na ravnim površinama nestaje.
- **Prikaz 60 Hz.** Dok se naredni frejm renderuje, posljednja slika se svakih 16 ms preprojektuje na trenutnu kameru (piksel po piksel, prema dubini, kao *asynchronous reprojection* u VR-u). Okretanje kamere je zato glatko i kad render traje 200 ms. GLFW se poziva samo iz glavne niti, koja je i OpenMP nit 0 i između redova opslužuje prozor.
- **Sudari.** Kamera ne prolazi kroz zidove, aute i palme (zraka u smjeru kretanja, klizanje uz prepreku) i drži se iznad tla. Iza hotela, gdje ulice nisu modelovane, može samo iznad 30 m.
- **Pogledi, tura, noć.** Devet sačuvanih pogleda (bulevar, crveni auto, hromirana skulptura, diner, plaža, raskrsnica, iznad palmi, red hotela, okrugli stakleni neboder) s glatkim preletom. Filmska tura od 10 tačaka (49,5 s) ide po monotonom kubnom splajnu, koji ne prebacuje između tačaka, pa ne ulazi u tlo. Program provjerava da tura nigdje ne prolazi kroz scenu. Noćni režim mijenja nebo, sunce, ekspoziciju i bloom, a neon postaje glavno svjetlo.

Za kretanje je scena proširena dijelom koji statična kamera ne vidi: bulevar se nastavlja iza nje (hoteli, palme, lampe, auti, treća raskrsnica), a iza hotela su gradski blokovi s osvijetljenim prozorima. Taj dio se dodaje na kraj generatora scene, pa scene 11 i 12 u `raytracer`-u ostaju bit po bit iste. Prošireni grad ima 1.082.220 trouglova, 7594 četverougla, 25.177 kapsula, 928 sfera i 9998 neonskih svjetala.

**Mjerenja** (Apple M5, BVH4, let po cijeloj turi, 240 frejmova, osvjetljenje 480×270 s dubinom 4, sve sa denoiserom; `walkthrough --bench`, sva četiri mjerenja jedno za drugim; vremena u ms po frejmu):

| Geometrija | Način | ms po frejmu | fps | G-buffer + reprojekcija | Path tracing | Denoiser | Razvlačenje | Obrada |
| ---------- | ----- | -----------: | --: | ----------------------: | -----------: | -------: | ----------: | -----: |
| puna (960×540) | sekvencijalno | 1486,1 | 0,67 | 298,0 | 1072,8 | 42,2 | 21,5 | 51,6 |
| puna (960×540) | OpenMP, 10 niti | 238,6 | 4,19 | 50,8 | 162,1 | 9,6 | 5,0 | 11,0 |
| pola (480×270, `--half-res-moving`) | sekvencijalno | 1081,2 | 0,92 | 66,3 | 967,2 | 36,7 | – | 11,0 |
| pola (480×270, `--half-res-moving`) | OpenMP, 10 niti | 199,3 | 5,02 | 13,6 | 172,1 | 10,2 | – | 3,4 |

Ubrzanje je 6,23× s punom geometrijom i 5,43× s pola rezolucije. Puna geometrija košta oko 20% vremena frejma (238,6 umjesto 199,3 ms), uglavnom zbog četiri puta više primarnih zraka u G-bufferu. Path tracing je 68% vremena frejma (86% kod pola rezolucije), pa je to dio koji će GPU faza preuzeti. U prozoru (960×540, adaptivan broj piksela po frejmu) filmska tura je s punom geometrijom imala 6,2 renderovana frejma u sekundi i prikaz 48,4 fps (warp jedne slike 8,2 ms), a sa svim na pola rezolucije 8,5 renderovanih frejmova i prikaz 52,5 fps. Sekvencijalni i paralelni frejmovi su bit po bit isti (svaki red ima svoje sjeme).

## GPU verzija (OpenCL)

U Checkpointu 6 statična slika Neon Coast scene (`--scene 11` i `12`) renderuje se i na grafičkoj kartici: `raytracer --mode gpu`. Verzija je namjerno **naivna**. GPU radi isti algoritam kao CPU (`src/path_tracer.h`), s istim BVH-om (binarni, `bvh.h`), bez ikakvih GPU optimizacija:

- jedna GPU nit po pikselu;
- jedna putanja (uzorak) po pikselu u jednom pokretanju kernela;
- cijeli path tracer u jednom kernelu (*megakernel*);
- sve u `float`: Apple GPU nema `double`, a na ostalim GPU-ovima je `double` višestruko sporiji.

Isti kernel koristi i interaktivni pregled (`interactive --mode gpu`, vidi [ispod](#interaktivni-pregled-na-gpu-u)). Rađena je u OpenCL-u, koji radi na Apple M5 i na Intel, AMD i NVIDIA grafici. Kolega na svojoj grani radi CUDA verziju s istim strukturama podataka (vidi [Napomene za CUDA verziju](#napomene-za-cuda-verziju)).

```
# macOS / Linux (OpenCL se pronađe sam; CMake ispiše "OpenCL found: raytracer --mode gpu enabled")
./build/Release/raytracer --scene 11 --mode gpu --out output/neon_coast_gpu.ppm

# Windows
build\Release\raytracer.exe --scene 11 --mode gpu --out output\neon_coast_gpu.ppm
```

| Opcija | Značenje | Podrazumijevano |
| ------ | -------- | --------------- |
| `--mode gpu` | renderovanje na GPU-u (samo scene 11 i 12; BVH je uvijek `binary`) | |
| `--gpu-group WxH` | veličina work-grupe (niti koje rade zajedno na jednoj jezgri GPU-a) | `8x8` |
| `--gpu-batch N` | broj uzoraka po pikselu u jednom pokretanju kernela | 1 |
| `--gpu-check FILE` | umjesto renderovanja: poređenje prvog pogotka svakog piksela s CPU-om i slika razlika (`none` = bez slike) | |
| `--save-linear FILE` | (svi načini) i slika prije obrade, u `float`-ovima (PFM), za `tools/compare_images.py` | |

OpenCL na macOS-u dolazi sa sistemom. Na Windowsu CMake nalazi OpenCL ako je instaliran SDK (npr. CUDA Toolkit ili OpenCL SDK proizvođača grafike), a na Ubuntuu paketi `ocl-icd-opencl-dev` i `opencl-headers`. Za pokretanje treba i drajver grafike. Bez OpenCL-a (`cmake -B build -DENABLE_OPENCL=OFF`, ili ako CMake ne nađe OpenCL) program se gradi kao prije, samo bez `--mode gpu`.

OpenCL drajver prevodi izvorni kod kernela (`src/gpu/kernels/*.cl`) pri pokretanju programa. Prvo prevođenje traje dio sekunde, a poslije drajver uzima prevedeni kod iz svog keša. Folder s kernelima CMake upisuje u program, a može se zadati i varijablom okruženja `RT_GPU_DIR`. Varijabla `RT_GPU_BUILD_OPTIONS` dodaje opcije prevodiocu kernela, npr. `-cl-opt-disable` (bez optimizacija, vidi [Ponovljivost GPU slike](#ponovljivost-gpu-slike)).

### Kako radi

```
CPU (kao i do sada)                    CPU -> GPU                          GPU
-------------------                    ----------                          ---
scena Neon Coast + BVH  --gpu_exporter-->  ravni nizovi (gpu_scene.h)  --kopija-->  isti nizovi u memoriji GPU-a
(C++ objekti, pokazivači,              čvorovi BVH-a, primitivi,                     |
 virtualne funkcije)                   materijali, teksture, svjetla,                v
                                       parametri (kamera, nebo)       kernel render_samples, spp puta:
                                                                      nit (i, j) prati 1 putanju kroz piksel (i, j)
                                                                      i dodaje je u akumulacioni bafer
slika = bafer / spp  <--kopija nazad-- akumulacioni bafer (float4 po pikselu)  <------+
obrada (bloom, ACES) na CPU-u, PPM
```

1. **Scena se pravi na CPU-u**, isto kao za CPU renderovanje (1,5 s).
2. **`gpu_exporter` (`src/gpu/gpu_export.h`)** je prepisuje u ravne nizove. GPU ne može raditi s pokazivačima ni s virtualnim funkcijama, pa:
   - pokazivač postaje indeks u niz;
   - virtualna funkcija postaje polje `type` i `switch` u kernelu;
   - parametri različitih materijala dijele isti `union`.
   Strukture su u `src/gpu/gpu_types.h`, koji prevode i C++ kompajler i OpenCL kompajler, pa obje strane vide isti raspored bajtova. Pri pokretanju kernel `struct_sizes` provjeri 17 veličina i pomaka struktura, a host prije slanja provjeri da svaki indeks u nizovima pokazuje unutar svog niza (`check_indices`), jer GPU granice nizova ne provjerava.
3. **Kernel `render_samples`** (`src/gpu/kernels/path_tracer.cl`) se pokreće `spp` puta. Svaka nit uzme svoj piksel, napravi zraku kamere i prati putanju funkcijom `trace_path`, koja je linija po linija ista kao na CPU-u.
   - Rekurzivni obilazak BVH-a je zamijenjen petljom sa stekom od 64 elementa, jer GPU funkcija ne može pozvati samu sebe.
   - Svaka nit ima svoj mali generator slučajnih brojeva (PCG, 4 bajta stanja). Njegovo sjeme je izvedeno iz para (piksel, broj uzorka), pa rezultat ne zavisi od toga koja nit i kojim redom računa piksel. Slika bi zato trebala biti ista pri svakom pokretanju, ali na Apple M5 nije sasvim (vidi [Ponovljivost GPU slike](#ponovljivost-gpu-slike)).
4. **Slika se kopira nazad** i dijeli s brojem uzoraka. Obrada (bloom, ACES) je ista funkcija kao za CPU sliku.

| Datoteka | Sadržaj |
| -------- | ------- |
| `gpu/gpu_types.h` | ravne strukture (primitiv, čvor BVH-a, materijal, tekstura, svjetlo, nebo, parametri) |
| `gpu/gpu_scene.h` | `gpu_scene`: svi nizovi scene; GPU backend vidi samo ovo |
| `gpu/gpu_export.h` | `gpu_exporter`: CPU scena → `gpu_scene` |
| `gpu/gpu_render.h` | sučelje: `gpu_render`, `gpu_primary_hits` (zamjena bez OpenCL-a) |
| `gpu/opencl_render.cc` | OpenCL dio: izbor GPU-a, prevođenje kernela, baferi, pokretanja, mjerenje vremena |
| `gpu/gpu_check.h` | provjera geometrije CPU vs GPU (`--gpu-check`) |
| `gpu/kernels/common.cl` | podaci scene, generator slučajnih brojeva, zraka, zapis pogotka |
| `gpu/kernels/geometry.cl` | presjeci (trougao, sfera, četverougao, kapsula), test kutije, obilazak BVH-a |
| `gpu/kernels/textures.cl` | proceduralni šum, teksture, neravnine (asfalt, more) |
| `gpu/kernels/materials.cl` | materijali: `sample` i `emitted` za svaku vrstu |
| `gpu/kernels/sky_lights.cl` | nebo i sunce, izbor neonske cijevi (mreža svjetala) |
| `gpu/kernels/path_tracer.cl` | uzorkovanje svjetla, `trace_path`, kerneli |

**Svaka GPU funkcija ima CPU par istog imena**, pa se kod čita usporedo:

| CPU | GPU |
| --- | --- |
| `camera::get_ray` | `camera_ray` |
| `render_row` / `render_image` (red po red, niti) | kernel `render_samples` (piksel po piksel, GPU niti) + petlja u `gpu_render` |
| `trace_path`, `sample_sun`, `sample_sun_lobe`, `sample_tubes`, `sun_inscatter`, `lobe_eval` | iste funkcije (`lobe_value` umjesto `lobe_eval::operator()`) |
| `hittable_list::hit` | `world_hit` |
| `bvh_node::hit` (rekurzija) | `hit_bvh` (petlja sa stekom) |
| `aabb::hit_scalar` | `hit_box` |
| `triangle::hit`, `sphere::hit`, `quad::hit`, `capsule::hit` | `hit_triangle`, `hit_sphere`, `hit_quad`, `hit_capsule` (`switch` u `hit_primitive`) |
| `material::sample`, `material::emitted_ray` (virtualne) | `material_sample`, `material_emitted` (`switch`) + `glossy_sample`, `leaf_sample`, ... |
| `texture::value` (virtualna) | `texture_value` (`switch`) |
| `pnoise::hash2`, `noise2`, `fbm2`, ... | `pn_hash2`, `pn_noise2`, `pn_fbm2`, ... |
| `sunset_sky::radiance`, `haze_color`, `sample_sun` | `sky_radiance`, `sky_haze_color`, `sky_sample_sun` |
| `tube_light_list::pick_at`, `pick` | `pick_light_at`, `pick_light_global` |
| `random_double` (`mt19937` po niti) | `random_float` (PCG po niti i uzorku) |

**Razlike koje je GPU nametnuo** (sve su opisane u komentarima koda):

- `float` umjesto `double`. Konstante sunca (npr. 1 − cos 0,012) računa host u `double`-u. Kutije BVH-a se zaokružuju prema van, da `float` kutija uvijek sadrži `double` kutiju.
- Sfere i kapsule rješavaju jednačinu presjeka od tačke zrake najbliže objektu: centru sfere, odnosno osi cilindra. U `float`-u bi računanje od početka zrake izgubilo sve cifre tanke neonske cijevi udaljene 100 m. Normala se računa iz istih malih vektora.
- Nema rekurzije (stek za BVH) i nema dinamičke memorije.

### Provjera ispravnosti

Slike CPU-a i GPU-a ne mogu se porediti piksel po piksel. Svaki piksel je prosjek slučajnih putanja, a GPU koristi druge slučajne brojeve (i `float`), pa je šum u svakom pikselu drugačiji, iako obje slike procjenjuju istu tačnu sliku. Zato se provjerava na dva načina (`python3 tools/gpu_verify.py`, oko 25 minuta, od toga 16 za CPU referencu):

1. **Geometrija** (`--gpu-check`): zraka kroz centar piksela ne koristi slučajne brojeve, pa CPU i GPU moraju pogoditi isti objekat, na istoj udaljenosti, s istom normalom. Scena 11 u punoj veličini: isto u **99,999%** piksela (921.591 od 921.600). Preostalih 9 su ivice i površine koje se skoro dodiruju.
2. **Statistika:** CPU i GPU slike sa N = 16, 64, 256 i 1024 uzorka (320×180) porede se s CPU referencom od 4096 uzoraka:
   - srednja svjetlina mora biti ista kao kod reference, do šuma: z = razlika / standardna greška, |z| < 3;
   - greška (RMSE svjetline L/(1+L), bez 1% najgorih piksela, tj. *fireflies*) mora padati kao 1/√N, jednako za GPU i CPU. Greška u nekoj GPU formuli bi dala sliku koja konvergira ka drugoj slici, pa bi greška prestala padati.

| N | razlika srednje svjetline, CPU (z) | GPU (z) | greška CPU | greška GPU | pad CPU | pad GPU | očekivani pad |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | +0,36% (0,17) | −3,45% (−1,90) | 0,03498 | 0,03461 | | | |
| 64 | +1,26% (1,22) | −0,34% (−0,33) | 0,01835 | 0,01809 | 1,91 | 1,91 | 1,99 |
| 256 | −0,42% (−0,92) | +0,66% (1,27) | 0,00948 | 0,00955 | 1,94 | 1,89 | 1,96 |
| 1024 | +0,48% (1,86) | +0,24% (0,79) | 0,00519 | 0,00518 | 1,83 | 1,84 | 1,84 |

![Isti isječak scene 11, 1280×720, 256 uzoraka po pikselu: lijevo CPU (10 OpenMP niti), desno GPU (OpenCL)](docs/slike/gpu_vs_cpu.png)

Sve razlike srednje svjetline su u granicama šuma, a GPU greška je pri svakom N unutar 1,4% CPU greške. Obje greške padaju kao 1/√N. Očekivani pad je nešto manji od 2, jer i referenca ima šum. Rezultati su u `Project/benchmarks/results/Apple-M5_gpu-verify_<datum>.csv`, a objašnjenje računa je na početku `tools/compare_images.py`.

CPU dio nije promijenjen: slike scena 1, 7, 10, 11 i 12 su bit po bit iste kao na grani `main`.

#### Ponovljivost GPU slike

CPU slika je bit po bit ista pri svakom pokretanju. GPU slika na Apple M5 nije: dvije slike s istim postavkama razlikuju se u malom broju piksela. Šta smo utvrdili:

- Kernel ne zavisi od rasporeda niti: svaki piksel ima svoje slučajne brojeve i piše samo u svoj element bafera. Izvezeni nizovi i prevedeni program su isti u svakom pokretanju, a razlika se javlja i kad isti kernel u istom procesu renderuje sliku više puta.
- Ispis iz kernela (`printf`) za nekoliko piksela pokazao je mjesto razilaženja: čitanje `light_pglob[k]`, gdje je `k` upravo pročitan iz tabele ćelije mreže svjetala (`k = idx[j]` u `pick_light_at`), ponekad vrati vrijednost drugog elementa, najčešće elementa 0, iako je `k` ispravan i poslije se ispravno koristi.
- `k = clamp(idx[j], 0, n − 1)` ne mijenja nijedan ispravan indeks (host ih je sve provjerio, `check_indices`), a te greške nestaju.
- Ostaju rijetke razlike koje uvijek pokriju tačno jedan blok od 8×4 piksela, tj. jednu grupu od 32 niti koje GPU izvršava zajedno. Njihov uzrok nismo našli.
- Kako takav blok izgleda, vidi se u `interactive --mode gpu`, gdje svako pokretanje kernela daje jedan uzorak u nuliran bafer. Od sedam blokova koje smo vidjeli u 25 pokretanja (`interactive` i `raytracer`, 640×360, 4–8 uzoraka), pet je u jednom uzorku izgubilo plavu (z) komponentu, a dva crvenu i zelenu (x, y). Ostale komponente su bile tačne. To liči na izgubljenu polovinu (8 bajta) 16-bajtnog upisa `accum[pixel]` jedne grupe od 32 niti, ali to nismo dokazali.
- Bez optimizacija prevodioca (`RT_GPU_BUILD_OPTIONS=-cl-opt-disable`) slika je uvijek ista, ali je renderovanje 3,2× sporije. Uzrok je, dakle, u kodu koji Appleov OpenCL prevodilac generiše za ovaj GPU (Apple je OpenCL proglasio zastarjelim 2018. godine). CUDA verzija će pokazati da li isti kernel na NVIDIA GPU-u uvijek daje istu sliku.

Scena 11, 320×180, 16 uzoraka, svako pokretanje je poseban proces:

| Verzija kernela | pokretanja | ista kao prvo | razlika od prvog |
| --- | ---: | ---: | --- |
| bez `clamp` | 8 | 0 od 7 | 61–113 piksela |
| s `clamp` (trenutni kod) | 12 | 7 od 11 | 32 piksela (jedan blok 8×4) |
| s `clamp`, bez optimizacija | 6 | 5 od 5 | – |

Pri 1280×720 i 32 uzorka dvije slike bez `clamp`-a razlikuju se u 2032 piksela (0,22%), a s njim u 256 (0,028%). Razlike su rijetke, pa ne utiču na statističku provjeru. Ponovljivost se provjerava ovako:

```
./build/Release/raytracer --scene 11 --width 320 --spp 16 --mode gpu --out none --save-linear a.pfm
./build/Release/raytracer --scene 11 --width 320 --spp 16 --mode gpu --out none --save-linear b.pfm
python3 tools/compare_images.py --exact a.pfm b.pfm
```

### Mjerenja

MacBook Air s Apple M5 (10 CPU jezgri; GPU s 8 jezgri, s memorijom zajedničkom s CPU-om), scena 11, binarni BVH i za CPU i za GPU, `tools/benchmark_gpu.py`. Vrijeme ne uključuje izgradnju scene (1,5 s). Kod GPU-a uključuje izvoz scene, pripremu GPU-a, kopiranja i obradu slike.

| Način | 640×360, 16 uzoraka, hladan čip | ubrzanje | 640×360, 64 uzorka, zagrijan čip | ubrzanje |
| ----- | ---: | ---: | ---: | ---: |
| sekvencijalno | 58,77 s | 1,00× | 250,36 s | 1,00× |
| OpenMP, 10 niti | 10,41 s | 5,65× | 65,48 s | 3,82× |
| GPU | 4,44 s | **13,2×** | 19,32 s | 13,0× |

- **Hladan čip:** pauza od 90 s prije svakog mjerenja, punjač priključen, medijan 3 mjerenja. GPU je 2,34× brži od 10 CPU niti. MacBook Air nema ventilator, pa se čip pri dugom radu svih jezgri zagrije i uspori. U nizu mjerenja bez pauza (desno) OpenMP je po uzorku bio 57% sporiji nego s hladnim čipom, GPU 12%, a jedna nit 7%.
- **Puna veličina** (1280×720, 256 uzoraka), tri serije: GPU 263–315 s, a 10 CPU niti 1077–2279 s, pa je GPU 3,7–8,7× brži. Dugo CPU renderovanje (18–38 minuta) teče na zagrijanom čipu: po uzorku je bilo 62–242% sporije nego s hladnim čipom, a GPU najviše 11%. Ranije je CPU s BVH4 u boljim uslovima trebao 583,4 s, što je i dalje 2,2× sporije od GPU-a.
- **Kopiranje** na GPU traje 1 ms, a nazad 4 ms, jer CPU i GPU dijele memoriju. Skoro sve vrijeme je u kernelima.
- **Veličina work-grupe** (`--gpu-group`, 8 uzoraka): grupe od 4×4 do 16×16 razlikuju se najviše 3% (najbrža je 16×8), a red 256×1 je 25% sporiji. Susjedni pikseli u kvadratu prate sličnije putanje, pa niti grupe rade sličniji posao.
- **Uzorci po pokretanju kernela** (`--gpu-batch` od 1 do 16) ne mijenjaju vrijeme više od ±3%. Pokretanje kernela je jeftino u odnosu na njegov posao.

Rezultati su u `Project/benchmarks/results/Apple-M5_gpu_<datum>.csv`.

### Ukratko

- **Šta radi:** istu sliku kao `--mode openmp`, ali je računa grafička kartica. Jedna GPU nit računa jedan piksel, a kernel se pokrene jednom za svaki uzorak po pikselu.
- **Kako scena dođe na GPU:** GPU ne razumije C++ objekte, pokazivače ni virtualne funkcije. `gpu_exporter` zato prepiše scenu u ravne nizove: indeks umjesto pokazivača, polje `type` i `switch` umjesto virtualne funkcije. Ti nizovi se jednom kopiraju na GPU.
- **Šta radi jedna nit:** isto što CPU radi za jedan piksel. Napravi zraku kamere, prati je kroz scenu (BVH obilazi petljom sa stekom umjesto rekurzijom), na svakom pogotku uzorkuje sunce i neon i izabere sljedeći smjer. Rezultat doda u bafer svog piksela.
- **Zašto je slika ista:** isti algoritam, isti BVH i iste formule (svaka GPU funkcija ima CPU par istog imena). Razlikuju se samo slučajni brojevi i preciznost (`float`), pa se geometrija poredi tačno, a osvjetljenje statistički. Bit po bit ista pri svakom pokretanju GPU slika na Apple M5 nije, zbog greške koju pripisujemo Appleovom prevodiocu (vidi [Ponovljivost GPU slike](#ponovljivost-gpu-slike)).
- **Koliko je brže:** s hladnim čipom 13,2× od jedne niti i 2,34× od 10 CPU niti (scena 11, 640×360). Kopiranja i pokretanja kernela su zanemarljivi, pa vrijeme troše sami kerneli.
- **Zašto nije brže:** niti koje GPU izvršava zajedno (po 32) prate različite putanje, pa dio njih čeka. Obilazak BVH-a čita memoriju razbacano, a veliki kernel troši mnogo registara. Brže verzije dijele path tracer na faze (*wavefront*) i grupišu zrake po materijalu, a naivna verzija to namjerno nema.
- **Šta slijedi:** walkthrough na GPU-u (G-buffer, reprojekcija, denoiser rade piksel po piksel), zatim optimizacije i poređenje s CUDA verzijom.

### Interaktivni pregled na GPU-u

`interactive` može uzorke Neon Coast scene računati na GPU-u (`--mode gpu`, scene 11 i 12):

```
# macOS / Linux
./build/Release/interactive --scene 11 --mode gpu
./build/Release/interactive --scene 11 --mode gpu --fullscreen     # preko cijelog ekrana

# Windows
build\Release\interactive.exe --scene 11 --mode gpu
```

GPU zamjenjuje samo računanje uzoraka. Bafer akumulacije, reprojekcija, obrada slike, kontrole i `--max-spp` ostaju isti kao u CPU načinima.

- **Isti kernel kao statična slika.** Klasa `gpu_sampler` (`gpu/gpu_render.h`) jednom izveze scenu i kopira je na GPU. Svaki prolaz postavi kameru tog prolaza (`gpu_exporter::camera_params`) i pokrene kernel `render_samples` za jedan uzorak po pikselu. Redni broj uzorka raste sa svakim prolazom, pa svaki prolaz dobija nove slučajne brojeve.
- **Trake redova.** Kernel koji je pokrenut ne može se zaustaviti, a jedan uzorak slike 1470×826 traje oko 1,2 s. Zato se prolaz pokreće u trakama redova (pomak mreže u `clEnqueueNDRangeKernel`). Traka traje oko jednog osvježavanja prozora (`1000 / --refresh-hz` ms), a njena visina se podesi nakon svake trake. Host svaku traku čim stigne doda u bafer, kao red kod CPU-a, pa se slika puni odozgo nadolje. Između dvije trake glavna nit opslužuje prozor, a pomjeranje kamere zaustavi prolaz na kraju trake. Bez prozora se cijela slika pokreće odjednom.
- **G-buffer na GPU-u.** Reprojekciji treba prvi pogodak kroz centar svakog piksela. CPU to radi na jednoj niti, što bi na punom ekranu trajalo duže od cijelog GPU prolaza. U GPU načinu to radi kernel `primary_hits` iz provjere geometrije, a host od dobijenog `t` računa tačku na istoj zraci kao `camera::primary_hit`.

MacBook Air s Apple M5, scena 11, `tools/benchmark_interactive_gpu.py --cooldown 20`: medijan 3 pokretanja, pauza od 20 s prije svakog, rezultati u `Project/benchmarks/results/Apple-M5_interactive-gpu_<datum>.csv`. Vrijeme prolaza je vrijeme do N uzoraka podijeljeno s N, zajedno s dodavanjem u bafer i obradom slike. Reprojekcija je jedno pomjeranje kamere za 10° (`--move-test 10`).

| | 640×360 | 1470×826 |
| --- | ---: | ---: |
| prolaz, CPU (OpenMP, 10 niti) | 0,60 s | 3,11 s |
| prolaz, GPU, cijela slika odjednom (bez prozora) | 0,25 s (2,42×) | 1,22 s (2,55×) |
| prolaz, GPU u trakama od 33 ms (kao s prozorom) | 0,28 s (2,10×) | 1,43 s (2,18×) |
| reprojekcija, G-buffer na CPU-u | 289 ms | 1338 ms |
| reprojekcija, G-buffer na GPU-u | 24 ms (12,2×) | 114 ms (11,7×) |

GPU je kao kod statične slike oko 2,4–2,6 puta brži od 10 CPU niti. Trake koštaju 15–17%: traka ima manje niti nego što GPU može držati u radu, a na kraju svake trake GPU čeka najsporije niti. `--gpu-band-ms` mijenja taj odnos brzine i odziva prozora. Sam prozor košta malo: s prozorom je 10 uzoraka na 640×360 bilo gotovo za 3,03 s (jedno mjerenje), a bez prozora s istim trakama za 2,84 s.

Provjere:

- Slika iz traka je bit po bit ista kao slika iz jednog pokretanja kernela, jer svaki piksel ima iste slučajne brojeve, bez obzira na trake. Izuzetak su poznati blokovi 8×4 (vidi [Ponovljivost GPU slike](#ponovljivost-gpu-slike)): od 8 pokretanja (640×360, 4 uzorka: tri s cijelom slikom, pet s trakama od 10 i 33 ms) 6 je dalo istu sliku, a dva su imala po jedan takav blok.
- Slika na GPU-u i na CPU-u izgleda isto, s istim šumom. Uzorci su drugi, pa se ne porede piksel po piksel (vidi [Provjera ispravnosti](#provjera-ispravnosti)).
- Reprojekcija s G-bufferom s GPU-a daje iste pomake po kvadrantima kao s CPU-a, a motion vektori se razlikuju u 2 od 230.400 piksela (`float` na GPU-u).
- CPU načini se nisu promijenili: sekvencijalne slike `interactive` (scene 10 i 11, i reprojekcija pri `--move-test`) bit po bit su iste kao prije ove izmjene. Statična GPU slika (`raytracer --mode gpu`) je također ista kao prije. Program se gradi i bez OpenCL-a i tada za `--mode gpu` javlja da GPU način nije dostupan.

### Napomene za CUDA verziju

CUDA verzija koristi iste strukture i isti izvoz scene:

- zadržava `gpu_types.h`, `gpu_scene.h`, `gpu_export.h`, `gpu_check.h` i `main.cc`;
- implementira tri funkcije iz `gpu_render.h` (`gpu_backend_name`, `gpu_render`, `gpu_primary_hits`) u svom `.cu` fajlu, umjesto `opencl_render.cc`;
- za `interactive --mode gpu` implementira i klasu `gpu_sampler` iz `gpu_render.h` (konstruktor, destruktor, `open`, `set_camera`, `trace_rows`, `primary_hits`); `trace_rows` pokreće `render_samples` samo za zadane redove, s pomakom mreže, što je u CUDA-i dodatni argument kernela s prvim redom;
- u CMake-u uključuje jezik CUDA i definiše `RT_HAVE_GPU` (OpenCL verzija to radi funkcijom `rt_use_gpu`, za `raytracer` i `interactive`).

GPU backend namjerno ne uključuje nijednu klasu CPU renderera. CPU kod je *header-only* i smije se prevesti samo u jednom fajlu (`main.cc`), a `.cu` fajl tako nvcc može prevesti bez njega. `gpu_types.h` se već prevodi i pod nvcc-om (`__CUDACC__`), jer CUDA ima svoj `float4` s istim rasporedom. Kerneli se prenose skoro mehanički:

| OpenCL | CUDA |
| ------ | ---- |
| `__kernel void render_samples(...)` | `__global__ void render_samples(...)` |
| `get_global_id(0)`, `get_global_id(1)` | `blockIdx.x * blockDim.x + threadIdx.x`, isto za `y` |
| work-grupa 8×8, NDRange W×H | blok `dim3(8, 8)`, mreža `dim3((W+7)/8, (H+7)/8)` |
| `__global const T*` | obični pokazivač na memoriju uređaja |
| `__constant gpu_params* P` | `__constant__ gpu_params P` (`cudaMemcpyToSymbol`) ili argument po vrijednosti |
| `float3` s operatorima, `dot`, `cross`, `normalize`, `length`, `.xyz` | `float3` bez operatora: pomoćne funkcije (npr. `helper_math.h`), `make_float3(v.x, v.y, v.z)` |
| `(float3)(a, b, c)` | `make_float3(a, b, c)` |
| `clCreateBuffer(..., CL_MEM_COPY_HOST_PTR, ...)` | `cudaMalloc` + `cudaMemcpy` |
| `clEnqueueNDRangeKernel` + `clWaitForEvents` | `render_samples<<<grid, block>>>(...)` + `cudaDeviceSynchronize` |
| `clEnqueueReadBuffer` | `cudaMemcpy(..., cudaMemcpyDeviceToHost)` |
| `clBuildProgram` pri pokretanju | nvcc pri buildu |

Ispravnost CUDA verzije se provjerava isto kao OpenCL verzije: `raytracer --scene 11 --mode gpu --gpu-check none` i `python3 tools/gpu_verify.py`. Vrijedi provjeriti i ponovljivost (`compare_images.py --exact`, vidi [Ponovljivost GPU slike](#ponovljivost-gpu-slike)): ako CUDA slika bude uvijek ista, to potvrđuje da je razlika kod OpenCL verzije greška Appleove platforme, a ne našeg kernela.

## Mjerenje performansi

Skripte su u `Project/tools/`, koriste samo standardnu Python biblioteku (3.8+) i pokreću se iz foldera `Project/` nakon Release builda (`python` umjesto `python3` na Windowsu). Laptop treba biti na punjaču, u režimu visokih performansi, s ugašenim ostalim programima. Rezultati idu u `Project/benchmarks/results/<procesor>_<varijanta>_<datum>.csv`.

| Skripta | Šta mjeri |
| ------- | --------- |
| `benchmark_raytracer.py` | `raytracer`: sequential i openmp za 1, 2, 4, ... niti; medijan, ubrzanje, efikasnost, provjera da je slika identična sekvencijalnoj |
| `benchmark_interactive.py` | `interactive --no-window`: vrijeme akumulacije do N uzoraka po broju niti |
| `benchmark_raytracer_schedules.py` | `raytracer`: 13 OpenMP rasporeda (`static`, te `static`/`dynamic`/`guided` s komadima 1, 4, 8, 16), mjereno u krugovima |
| `benchmark_interactive_schedules.py` | isto za `interactive` |
| `merge_results.py` | spaja CSV-ove svih računara u `benchmarks/summary.md` |
| `benchmark_gpu.py` | `raytracer --mode gpu`: CPU (sekvencijalno, OpenMP) prema GPU-u na sceni 11, veličine work-grupe, uzorci po pokretanju kernela, puna veličina; vremena GPU faza |
| `benchmark_interactive_gpu.py` | `interactive --mode gpu` prema `--mode openmp` na sceni 11: vrijeme prolaza (cijela slika i trake redova), prva slika, reprojekcija s G-bufferom na CPU-u i GPU-u |
| `gpu_verify.py` | ispravnost GPU slike: provjera geometrije i statističko poređenje s CPU referencom (vidi [GPU verzija](#gpu-verzija-opencl)) |
| `compare_images.py` | poređenje PFM slika (`--save-linear`) s referencom: srednja svjetlina, z, greška; `--exact`: koliko piksela nije bit po bit isto |

```
python3 tools/benchmark_raytracer.py --quick                 # provjera da sve radi (~1 min)
python3 tools/benchmark_raytracer.py                         # 400x400, 100 spp, dubina 20, 3 ponavljanja
python3 tools/benchmark_raytracer.py --bvh bvh4-simd         # isto sa SIMD-om (i --bvh binary, --bvh bvh4)
python3 tools/benchmark_raytracer.py --threads 1,4,8,10      # zadani brojevi niti
python3 tools/benchmark_interactive.py
python3 tools/benchmark_raytracer_schedules.py               # svi rasporedi, sve logičke jezgre
python3 tools/merge_results.py
python3 tools/benchmark_gpu.py                               # GPU prema CPU-u na sceni 11 (~30 min)
python3 tools/gpu_verify.py                                  # provjera ispravnosti GPU slike (~25 min)
python3 tools/benchmark_interactive_gpu.py --cooldown 20    # interactive: GPU prema CPU-u (~15 min)
```

Skripte same postavljaju `OMP_SCHEDULE` (`--schedule`, podrazumijevano `dynamic,1`) i upisuju ga u CSV.

**Računari na kojima je mjereno:**

| Računar | Jezgre | SIMD | Napomena |
| ------- | ------ | ---- | -------- |
| Apple M5, macOS, Apple clang | 10: 4 performansne + 6 efikasnih | NEON (AVX2 nema) | OpenMP: `brew install libomp` |
| AMD Ryzen AI 9 HX 370 | 12 / 24 niti: 4 Zen 5 + 8 Zen 5c | AVX2, AVX-512 | |
| Intel Core i5-1135G7, Windows, MSVC | 4 / 8 niti (hyper-threading) | AVX2, AVX-512 | MSVC `/openmp` je OpenMP 2.0 |
| Intel Core i5-7200U, Windows | 2 / 4 niti (hyper-threading) | AVX2 | |

Svako builda kod kod sebe; binarni fajl preveden s AVX2 ne radi na računaru bez AVX2.

## Struktura projekta

```
docs/                 <- finalni izvještaj i izvještaji po checkpointima (PDF + izvor), slike za README
Project/
├── CMakeLists.txt
├── src/
│   ├── main.cc           <- raytracer (opcije, scene 1-12)
│   ├── interactive.cc    <- interaktivni pregled s akumulacijom i reprojekcijom
│   ├── walkthrough.cc    <- prolaz kroz Neon Coast u realnom vremenu
│   ├── walk/             <- kamera i sudari, G-buffer, reprojekcija, denoiser, HUD (za walkthrough)
│   ├── animation.cc      <- animacija kamere
│   ├── camera.h          <- kamera, render_row (jedan red slike, svoje sjeme)
│   ├── parallel_render.h <- sekvencijalno / OpenMP renderovanje cijele slike
│   ├── bvh.h, bvh4.h     <- binarni BVH; BVH4 sa AVX2 testom kutija, izbor --bvh
│   ├── scenes.h          <- finalna scena
│   ├── neon_coast/       <- scena Neon Coast (11, 12): materijali, grad, rekviziti, raspored
│   ├── path_tracer.h     <- path tracer s uzorkovanjem svjetla (za Neon Coast)
│   ├── lights.h, sky.h   <- neonske cijevi kao svjetla (RIS, mreža svjetala); nebo u zalasku
│   ├── triangle.h, capsule.h, mesh.h <- trouglovi, kapsule, generisanje mreža trouglova
│   ├── postprocess.h     <- bloom, tone mapping, kolor-grading
│   ├── gpu/              <- GPU verzija: ravne strukture, izvoz scene, OpenCL dio, kerneli (gpu/kernels/*.cl)
│   ├── gl_display.h      <- GLFW prozor
│   └── ...               <- materijali, teksture, geometrija (prema knjizi)
├── images/           <- earthmap.jpg (tekstura)
├── tools/            <- Python skripte za mjerenje
├── benchmarks/       <- results/*.csv: rezultati mjerenja sa svakog računara
└── output/           <- renderovane slike (nije u gitu)
```

## Mogućnosti renderera

- **Kamera:** podesiva pozicija, smjer, vidno polje i omjer stranica; antialiasing (više nasumičnih uzoraka po pikselu); dubinska oštrina (defocus blur).
- **Materijali:** `lambertian` (difuzni), `metal` (refleksija, podesivi fuzz), `dielectric` (staklo, refrakcija), `diffuse_light` (izvor svjetlosti), `isotropic` (raspršenje u volumenima).
- **Teksture:** jednobojna, šahovska (3D), slikovna (`stb_image`) i Perlin noise (turbulencija, mramor).
- **Geometrija:** sfere, četverouglovi (`quad`) i kutije (`box`), instance `translate` i `rotate_y`, volumeni konstantne gustoće (`constant_medium`: dim i magla).
- **Ubrzanje:** `aabb` (slab metoda), binarni BVH (podjela po najdužoj osi), BVH4 sa SIMD testom kutija, OpenMP paralelizacija po redovima.
- **Neon Coast (scene 11, 12):** trouglovi (Möller–Trumbore, glatke normale), kapsule, generisane mreže; materijali `glossy` (sloj laka), staklene fasade, tanko staklo, listovi, prozori sa sobama (*interior mapping*); path tracer s direktnim uzorkovanjem sunca i neona (RIS, mreža svjetala), mikrofacetni odsjaji, izmaglica i sunčevi zraci, naknadna obrada (bloom, ACES).
- **Izlaz:** PPM (`raytracer`), PNG (`interactive`, `animation`, `walkthrough`).
