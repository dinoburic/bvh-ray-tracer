---
title: "P16: BVH Ray Tracer"
doc_type: Projektni izvještaj
milestone: "GPU faza: scena Neon Coast i walkthrough"
subject: Paralelni računarski sistemi
mentor: dr. Tarik Hrnjić
authors:
  - { name: Dino Burić, id: 2502/2026 }
  - { name: Ali Fazlić, id: 2590/2026 }
  - { name: Zijad Doglod, id: 2576/2026 }
  - { name: Ajdin Dželo, id: 2527/19540 }
date: Sarajevo, decembar 2026.
footer: "P16: BVH Ray Tracer  |  Neon Coast i walkthrough"
language: bs

abstract: |
  Za narednu fazu projekta, paralelizaciju na GPU, trebala nam je scena mnogo zahtjevnija od
  finalne scene iz knjige. Napravili smo originalnu scenu Neon Coast: obalni bulevar u zlatnom
  satu nakon kiše, sa hotelima, neonskim natpisima, palmama, autima i mnogo refleksija. Cijela
  scena je generisana kodom i ima oko 690.000 trouglova i 3229 neonskih cijevi. Za nju smo
  napisali novi path tracer koji sunce i neon uzorkuje direktno, a neonske cijevi bira RIS-om
  preko mreže svjetala. Stare scene 1–10 i dalje daju bit po bit iste slike. Zatim smo
  napravili program `walkthrough` za slobodno kretanje kroz scenu u realnom vremenu na CPU-u,
  s tehnikama iz igara: reprojekcijom uzoraka, denoiserom, geometrijom u punoj rezoluciji i
  prikazom od 60 Hz. Sa 10 OpenMP niti jedan frejm pri kretanju traje 238,6 ms, što je 6,23×
  brže od sekvencijalne verzije, a paralelni frejmovi su bit po bit isti kao sekvencijalni.
  Path tracing zauzima 68% vremena frejma i on je glavni kandidat za GPU. U izvještaju
  opisujemo kako je sve to urađeno, od stanja nakon finalnog izvještaja do sada: scenu,
  renderer, walkthrough, paralelizaciju, provjere i mjerenja.

references:
  - "Shirley, P., Black, T. D., Hollasch, S. Ray Tracing in One Weekend (serijal knjiga i kod). raytracing.github.io."
  - "Möller, T., Trumbore, B. (1997). Fast, Minimum Storage Ray-Triangle Intersection. Journal of Graphics Tools, 2(1)."
  - "van Dongen, J. (2008). Interior Mapping: A new technique for rendering realistic buildings. Computer Graphics International."
  - "Veach, E. (1997). Robust Monte Carlo Methods for Light Transport Simulation. Doktorska disertacija, Stanford University."
  - "Walter, B., Marschner, S., Li, H., Torrance, K. (2007). Microfacet Models for Refraction through Rough Surfaces. Eurographics Symposium on Rendering."
  - "Talbot, J., Cline, D., Egbert, P. (2005). Importance Resampling for Global Illumination. Eurographics Symposium on Rendering."
  - "Bitterli, B., Wyman, C., Pharr, M., Shirley, P., Lefohn, A., Jarosz, W. (2020). Spatiotemporal Reservoir Resampling for Real-Time Ray Tracing with Dynamic Direct Lighting. ACM Transactions on Graphics, 39(4)."
  - "Henyey, L. G., Greenstein, J. L. (1941). Diffuse radiation in the Galaxy. The Astrophysical Journal, 93."
  - "Schied, C. i sar. (2017). Spatiotemporal Variance-Guided Filtering: Real-Time Reconstruction for Path-Traced Global Illumination. High Performance Graphics."
  - "Dammertz, H., Sewtz, D., Hanika, J., Lensch, H. (2010). Edge-Avoiding À-Trous Wavelet Transform for Fast Global Illumination Filtering. High Performance Graphics."
  - "Kopf, J., Cohen, M., Lischinski, D., Uyttendaele, M. (2007). Joint Bilateral Upsampling. ACM Transactions on Graphics, 26(3)."
  - "Fritsch, F. N., Carlson, R. E. (1980). Monotone Piecewise Cubic Interpolation. SIAM Journal on Numerical Analysis, 17(2)."
---

# Polazno stanje i cilj

Nakon finalnog izvještaja projekat je imao ray tracer prema serijalu knjiga *Ray Tracing in One Weekend* [1] sa deset scena, binarnim BVH-om i BVH4 sa SIMD testom četiri kutije odjednom, OpenMP paralelizacijom po redovima slike, interaktivnim pregledom s reprojekcijom i animacijom kamere u GLFW prozoru. Osnova paralelizacije je funkcija `render_row` iz `camera.h`, koja renderuje jedan red slike i na početku postavlja sjeme generatora slučajnih brojeva (`rtw_seed`, jedan `mt19937` po niti) iz broja reda. Zato je paralelna slika bit po bit ista kao sekvencijalna. Prema finalnom izvještaju, BVH je finalnu scenu ubrzao oko 38 puta, najbolja OpenMP verzija je dala 5,31× na Apple M5 sa 10 niti, a BVH4 s 10 niti 6,3×.

Za GPU fazu asistent je tražio scenu koja izgleda kao savremena igra, a ne kao kugle iz knjige. Postavili smo tri cilja: (1) novu scenu, dovoljno tešku da GPU ima smisla, (2) renderer koji je može osvijetliti bez jakog šuma za razumno vrijeme i (3) program za kretanje kroz scenu u realnom vremenu, koji pokazuje gdje CPU staje i šta GPU treba preuzeti. Uslov je bio da ranija mjerenja ostanu važeća: scene 1–10 moraju davati iste slike kao prije, a svaki program mora imati sekvencijalni način rada (`--mode sequential`), jer je on osnova za računanje ubrzanja. Sav rad je na grani `feature/neon-coast-scene`, u commitu `9de5286` (26 datoteka, oko 6700 novih linija; scena 2514 linija, walkthrough s modulima 2099 linija).

# Scena Neon Coast

Scena je originalna: obalni bulevar u zlatnom satu, odmah nakon ljetne kiše. Sunce zalazi nad morem, pastelni Art Deco hoteli imaju neonske natpise, a mokri asfalt i lokve odražavaju sve oko sebe (Slika 1). Ništa se ne učitava iz datoteka. Svaki oblik nastaje u kodu pri pokretanju, uz privatni generator slučajnih brojeva s fiksnim sjemenom, pa je scena ista na svakom računaru. Izgradnja scene i BVH-a traje oko 0,9 s.

![Neon Coast, scena 12: 1920×1080, 1024 uzorka po pikselu, dubina 12. Renderovanje je trajalo 4942,5 s na Apple M5 (10 niti, BVH4).](neon_coast_scena12.png){width=13cm}

## Geometrija generisana kodom

Projektu smo dodali tri nova primitiva. **Trougao** (`triangle.h`) koristi Möller–Trumbore test [2], koji direktno rješava *o + t·d = a + u·(b−a) + v·(c−a)* po (t, u, v). Pogodak je unutar trougla za u ≥ 0, v ≥ 0, u + v ≤ 1, a interpolirane normale vrhova čine da mreža ravnih trouglova izgleda zaobljeno. **Kapsula** (`capsule.h`) je skup tačaka bližih od r duži a–b, tj. cilindar s polusferama na krajevima. To je oblik neonske cijevi, a s malim poluprečnikom i stubova, žica i rebara listova. **`mesh_builder`** (`mesh.h`) pravi mreže iz poprečnih presjeka (*loft*), cijevi duž izlomljene linije i diskove, a normale vrhova računa kao prosjek normala susjednih trouglova, ponderisan površinom. Iz presjeka su napravljeni karoserija auta, savijena debla palmi, grane sa stotinama listića i zaobljeni uglovi hotela.

Scena je podijeljena u module u `src/neon_coast/`:

- `nc_core.h`: kontekst scene i neonski font od linija i lukova na mreži 4×6. Svaki komad slova je kapsula i ujedno svjetlo. More, plaža i daleko tlo testiraju se odvojeno od BVH-a, jer bi inače sve njegove kutije postale ogromne.
- `nc_materials.h`: proceduralne teksture i posebni materijali.
- `nc_city.h`: ulica s raskrsnicama, hoteli u dva stila (klasični i *streamline* sa zaobljenim uglom i neonom koji prati krivinu) i neboderi.
- `nc_props.h`: palme, auti, semafori, lampe, autobuska stanica, klupe, kućice spasilaca, jedrilice.
- `scene_neon_coast.h`: raspored. Kolovoz zauzima |x| < 7 m duž ose z, hoteli počinju na x = −12 m, plaža se pruža do obale na x = 56 m, a raskrsnice su na z = −64 m i −196 m.

U BVH-u je oko 690.000 trouglova, 16.000 kapsula, 3.700 četverouglova i 600 sfera, a 3229 neonskih cijevi se uzorkuje kao svjetla.

## Materijali, teksture i nebo

Refleksije su najteži dio praćenja zraka, pa ih scena ima namjerno mnogo: mokri asfalt s lokvama, dva nebodera s ogledalskom fasadom, izlozi, staklene ograde balkona, hromirana skulptura, aluminijska *diner* prikolica, lak automobila, mokri pijesak i more s talasima. Novi materijal `glossy` ima sloj laka (Fresnel refleksija) preko obojene podloge, s podesivom hrapavošću i opcionalnom GGX raspodjelom. `curtain_wall` je ogledalska fasada od blago nagnutih panela s tamnim okvirima. Prozori koriste *interior mapping* [3]: iza ravnog stakla se za svaku zraku analitički računa koju bi površinu zamišljene sobe pogodila (zidovi, police, pult, krevet, lampa), pa sobe imaju dubinu i paralaksu bez ijednog dodatnog trougla. `leaf` dio svjetla propušta, pa palme svijetle ispred sunca. Sve teksture su proceduralne, iz deterministične šumne funkcije na cijelim brojevima: asfalt s oznakama, prelazima i lokvama, pločnik, štukatura, pijesak koji je tamniji prema vodi. Nebo (`sky.h`) ima gradijent od toplog horizonta do ljubičastog zenita, sjaj oko sunca, oblake od šuma i sunčev disk s tamnijim rubom.

# Renderer: path tracer s uzorkovanjem svjetla

Postupak iz knjige skuplja svjetlo samo kada slučajna putanja pogodi izvor. Scenu osvjetljavaju malo sunce i hiljade tankih neonskih cijevi, koje slučajne putanje skoro nikad ne pogode, pa bi slika bila puna svijetlih tačaka. Zato smo napisali novi path tracer (`src/path_tracer.h`). On se koristi samo za scene koje imaju opis osvjetljenja (`scene_lighting`), tj. scene 11 i 12, a stare scene idu starim putem. Da su njihove slike ostale bit po bit iste, provjeravali smo SHA-256 heševima slika scena 1, 7 i 10 nakon svake veće izmjene.

## Direktno uzorkovanje sunca i neona

Na svakoj difuznoj površini i svakom mutnom odsjaju (mokri asfalt, hrapavi metal) svjetla se uzorkuju direktno (*next event estimation*, [4]): šalje se zraka sjene prema slučajnoj tački sunčevog diska i prema jednoj neonskoj cijevi. Za mutni odsjaj gustina smjerova je poznata u zatvorenom obliku, pa se za izvučeni smjer svjetla može izračunati koliko ga odsjaj reflektuje. Za GGX [5] gustina mikrofaseta je *D(h) = α² / (π cos⁴θ (α² + tan²θ)²)*. Materijal s dva sloja dobija uzorkovanje svjetla za oba sloja s punim težinama, a putanja nastavlja kroz jedan od njih. Da se svjetlo ne bi brojalo dva puta, putanja koja napusti površinu na kojoj su svjetla uzorkovana ignoriše sunce i cijevi ako ih pogodi. Nakon oštrog odsjaja (lokva, lak, staklo) ih ne ignoriše, pa odsjaji sunca i natpisa u lokvama ostaju oštri.

Cijev se bira RIS-om (*resampled importance sampling*, [6]), idejom na kojoj počiva i ReSTIR [7]. Iz jeftine raspodjele p izvuče se M kandidata xᵢ i za svakog se bez zrake sjene procijeni doprinos p̂(xᵢ), uz težinu wᵢ = p̂(xᵢ)/p(xᵢ). Jedan kandidat y se zadrži s vjerovatnoćom srazmjernom težini, a doprinos se množi sa (1/M)·Σwᵢ / p̂(y). Procjena je nepristrasna, a bliske i jake cijevi se biraju mnogo češće od dalekih. Za statične slike M = 16. Pri procjeni se cijev tretira kao tanka linija: komad dužine ds i poluprečnika r na udaljenosti d pokriva prostorni ugao od oko 2r·sin φ·ds/d². Duge cijevi su podijeljene na komade do 0,6 m, pa scena ima 6766 uzorkovanih svjetala.

Kandidati dolaze iz prostorne mreže svjetala (`src/lights.h`), sa ćelijama od 4 m i dva sloja po visini. Za svaku ćeliju se unaprijed nađe 192 cijevi s najvećom važnošću *snaga / (d² + r₀²)*, gdje je d najkraća udaljenost od kutije ćelije do cijevi, pa je to gornja granica za svaku tačku u ćeliji. Da bi svaka cijev zadržala vjerovatnoću veću od nule, kandidat dolazi iz tabele ćelije s određenom vjerovatnoćom, a inače iz globalne tabele po snazi. Sve tabele su ravni nizovi, pogodni za prenos na GPU.

## Izmaglica, sunčevi zraci i obrada slike

Na segmentu putanje dužine d dio 1 − e^(−σd) svjetla zamjenjuje se bojom izmaglice (σ = 1/1400 m⁻¹), pa daleke zgrade blijede u zalazak. Izmaglica raspršuje i sunčevu svjetlost prema kameri: na zraci kamere bira se slučajna tačka i iz nje šalje zraka sjene prema suncu. Gdje palme i zgrade zaklanjaju sunce, zrak ostaje taman, pa se vide snopovi svjetla (jednostruko raspršenje, Henyey–Greenstein fazna funkcija [8]). Ruski rulet prekida duge putanje bez pristrasnosti. Ograničenje svjetline nakon difuznog odbijanja uklanja rijetke vrlo svijetle tačke (*firefly*), a *filter glossy* nakon difuznog odbijanja svaki odsjaj tretira kao barem malo mutan. Na kraju slijedi obrada kao u igrama (`src/postprocess.h`): ekspozicija, *bloom* u pet veličina, kontrast, ACES krivulja tonova, toniranje sjena i svjetla, vinjeta i sRGB.

## Popravka odsjaja sunca

Prva verzija je imala neprirodno jak, bijeli stub odsjaja sunca na mokrom asfaltu (Slika 2, lijevo). Popravili smo ga u četiri koraka:

1. GGX raspodjela umjesto prethodne, s mekanim gašenjem sjaja umjesto oštre ivice;
2. blage neravnine asfalta (*bump map*): amplituda 0,01 na 0,6 talasa po metru i sitno zrno amplitude 0,03 na 28 po metru, slabije u lokvama;
3. manje vlažan sloj laka (0,32 → 0,22);
4. umjetnički faktor `sun_lobe_scale = 0,08`, koji prigušuje sunce samo kroz mutne odsjaje, a oštre odsjaje u lokvama i na autima ostavlja netaknutim.

Varijante smo renderovali jednu pored druge (960×540, 32 uzorka) i birali najprirodniju.

![Odsjaj sunca na mokrom asfaltu, isti isječak scene 11 (960×540, 32 uzorka po pikselu). Lijevo: prva verzija. Desno: GGX, neravnine asfalta i sun_lobe_scale.](odsjaj_prije_poslije.png){width=13cm}

Konačna vremena su u Tabeli 1. Scena 12 je nakon popravke oko 10% sporija nego prije (4510,9 s), jer GGX i neravnine traže više računanja po uzorku.

| Scena | Rezolucija | Uzorci po pikselu | Dubina | Vrijeme (Apple M5, 10 niti, BVH4) |
|-------|-----------:|------------------:|-------:|----------------------------------:|
| 11 | 1280×720 | 256 | 10 | 583,4 s |
| 12 | 1920×1080 | 1024 | 12 | 4942,5 s |

: Vrijeme renderovanja statičnih slika scene Neon Coast.

Program `interactive` je dobio `--scene 11`, `--fullscreen` i taster F. Kamera kruži oko tačke u fokusu na udaljenosti od 2 do 60 m. Pri okretanju od 6° reprojekcija nađe historiju za 80–98% piksela. Jedan prolaz (uzorak po pikselu) traje oko 0,5 s na 640×360 i 2,5 s na 1470×826. To je dovoljno za razgledanje, ali ne i za kretanje.

# Walkthrough u realnom vremenu

`walkthrough` omogućava slobodno kretanje kroz scenu (WASD i miš) uz potpuni path tracing na CPU-u. Na Apple M5 sa 10 niti jedan uzorak po pikselu za 480×270 s dubinom 4 traje oko 160 ms. Prvo smo izmjerili od čega zavisi cijena uzorka (Tabela 2).

| Postavke (640×360, 8 uzoraka po pikselu) | Vrijeme |
|---|---:|
| dubina 10, M = 16, sunčevi zraci (kao statična slika) | 3,45 s |
| dubina 4 / 3 / 2 | 3,30 / 2,91 / 2,47 s |
| dubina 3, M = 4 | 2,60 s |
| dubina 3 / 2 / 1, M = 4, bez sunčevih zraka | 2,01 / 1,71 / 1,01 s |

: Cijena path tracinga scene 11 u zavisnosti od postavki (10 niti).

Dužina putanje je manje važna nego što smo očekivali: dubina 4 je samo 4% brža od dubine 10, jer većina putanja ionako završi rano (nebo, ruski rulet). Čak je i najjeftinija varijanta samo 3,4 puta brža od pune. Brzina se zato mora dobiti manjim brojem piksela i ponovnim korištenjem uzoraka iz prethodnih frejmova, i na tome je zasnovan cijeli walkthrough.

## Dva režima i jedan frejm

**U mirovanju** se računa puna rezolucija s dubinom 10, a uzorci se sabiraju do 1024 po pikselu. **Pri kretanju** se osvjetljenje računa na pola rezolucije, s dubinom 4 i M = 8. Uzorak dobijaju svi pikseli, svaki drugi (šahovsko polje) ili po jedan iz bloka 2×2. Raspored se mijenja iz frejma u frejm, a pikseli bez historije uvijek dobiju uzorak. Gustina se bira prema trajanju prethodnog frejma: iznad 160 ms se prepolovi, ispod 60 ms udvostruči. Četvrt sekunde nakon posljednjeg pomaka program se vraća u mirovanje i preuzima postojeće uzorke reprojekcijom. Svaki frejm prolazi kroz iste faze:

1. **G-buffer**: za svaki piksel jedna zraka kroz centar daje poziciju, normalu, udaljenost i boju površine.
2. **Reprojekcija**: tačka iz G-buffera se projektuje u prethodnu kameru i stari prosjek se uzima bilinearno od četiri susjeda, ali samo od onih koji gledaju istu površinu (razmak tačaka manji od 0,015·d + 0,02 m, skalarni proizvod normala veći od 0,8). Pri kretanju se pamti najviše 6 starih uzoraka, da slika ne kasni za kamerom.
3. **Path tracing**: po jedan uzorak za piksele iz izabranog podskupa.
4. **Denoiser**, razvlačenje na punu rezoluciju i obrada slike.

**Denoiser** radi u duhu SVGF-a [9]: četiri prolaza à-trous filtra 3×3 s razmacima 1, 2, 4 i 8 piksela [10]. Šum piksela se procjenjuje iz zbira kvadrata svjetline njegovih uzoraka, a kada ima manje od 4 uzorka, iz rasipanja svjetline susjeda s iste površine u prozoru 5×5. Težina susjeda q za piksel p je proizvod jezgre filtra i tri faktora:

- (n_p·n_q)³², za istu orijentaciju površine;
- exp(−|n_p·(x_q − x_p)|/τ − Δa/0,12), za istu ravan i sličnu boju (tolerancija τ raste s udaljenošću i razmakom prolaza);
- exp(−|l_p − l_q| / (4·σ_p)), za svjetlinu, gdje je σ_p procijenjena standardna devijacija šuma.

Šum na ravnim površinama tako nestaje, a ivice, neonska slova i sobe iza prozora ostaju oštri.

## Puna geometrija pri kretanju

U prvoj verziji je pri kretanju sve bilo na pola rezolucije, pa su novi dijelovi kadra bili mutni dok kamera ne stane. Primarne zrake su jeftine u odnosu na cijelu putanju, pa sada svaki frejm pri kretanju računa G-buffer u punoj rezoluciji. Postupak ima tri dijela.

**Zajednički G-buffer.** Kamera na pola rezolucije ima centre piksela pomjerene za četvrtinu piksela, pa piksel (i, j) gleda tačno kroz piksel (2i+1, 2j+1) pune rezolucije. Pozicija, normala i udaljenost se zato samo prepišu. Boja i primarno svjetlo se usrednjavaju preko površine piksela (težine 1-2-1 na 3×3), jer su i uzorci path tracinga rasuti po toj površini.

**Primarno svjetlo.** Uz G-buffer se pamti ono što primarna zraka vidi direktno, istom formulom kao u path traceru. Za površinu je to T·E + (1 − T)·H, gdje je E emisija (neon, osvijetljeni prozori, sobe iza stakla), T = e^(−σd) propusnost izmaglice, a H boja izmaglice. Za nebo je to boja neba sa suncem.

**Razvlačenje.** Svaki piksel pune rezolucije uzima ostatak svjetla (denoisirana slika minus primarno svjetlo) od najbližih piksela na pola rezolucije. Težina je šator poluprečnika 1,5 piksela pomnožen sa slaganjem površine: isto nebo ili površina, (n·n')⁸ i exp(−Δravni/τ − Δboje/0,3). To je zajednički bilateralni filtar (*joint bilateral upsampling*, [11]). Rezultat se množi omjerom boje piksela i interpolirane boje, ograničenim na 0,6–1,6, jer odsjaji ne prate boju podloge. Na kraju se dodaje tačno primarno svjetlo pune rezolucije. Ako nijedan susjed nije na istoj površini (tanak stub, list palme), uzima se onaj koji najbolje odgovara.

Ivice, natpisi, teksture, nebo između listova i sobe iza izloga su tako oštri i pri kretanju, a samo je meko osvjetljenje na pola rezolucije (Slika 3). Razvlačenje traje 5,0 ms po frejmu.

![Isti kadar filmske ture pri kretanju. Lijevo: puna geometrija (G-buffer 960×540, osvjetljenje 480×270). Desno: sve na pola rezolucije, kao u prvoj verziji.](puna_vs_pola_geometrija.png){width=15.9cm}

## Prikaz od 60 Hz i glavna nit

Prozor se osvježava do 60 puta u sekundi, nezavisno od renderovanja. Dok se novi frejm računa, posljednja gotova slika se prenosi u trenutnu kameru (*warp*, kao *asynchronous reprojection* u VR-u). Svaki piksel se prema svojoj poziciji u prostoru projektuje u novu kameru, a kada dva padnu na isto mjesto, pobjeđuje bliži (z-test). Male rupe se popune iz najbližeg susjeda (prstenovi poluprečnika 1–3), a dio koji je tek ušao u kadar uzima se iz stare slike u istom smjeru. Okretanje je zato glatko i kada frejm traje 200 ms. Jedan warp slike 960×540 traje 8,2 ms.

GLFW se smije pozivati samo iz glavne niti, a ona je ujedno OpenMP nit 0. Zato nit 0 nakon svakog svog reda (u G-bufferu i path tracingu) čita tastaturu i miš, pomjera kameru i osvježava prozor, dok ostale niti nastavljaju s narednim redovima. Ako se u mirovanju kamera pomjeri, nit 0 postavi atomsku zastavicu i preostali redovi se preskaču, a već dodani uzorci ostaju važeći.

## Kretanje, pogledi i tura

Kamera je kugla poluprečnika 0,25 m. Brzina prati tastere s eksponencijalnim ublažavanjem (0,15 s): 4 m/s, sa Shift pet puta brže, sa Alt četiri puta sporije. Prije pomaka kamera baca zraku u smjeru kretanja. Kada udari u prepreku, zadržava se samo komponenta pomaka paralelna prepreci, pa kamera klizi uz zid. Oko ostaje najmanje 0,35 m iznad tla, a iza hotela, gdje ulice nisu modelovane, kamera može samo iznad 30 m.

Program ima devet sačuvanih pogleda s glatkim preletom (tasteri 1–9) i noćni režim (N): sunce pada na −9° ispod horizonta, ekspozicija raste na 2,6 i neon postaje glavno svjetlo, uz prelaz od 5 s. Ima i foto režim s dubinskom oštrinom i autofokusom (O), screenshot (P) i HUD s mjerenjima (Slika 4). HUD koristi vlastiti bitmap font 5×7 i crta se u posebnu sliku širine 1920 piksela, koju OpenGL stapa preko renderovane slike.

Filmska tura (T) prolazi kroz 10 tačaka za 49,5 s. Ugao i vidno polje prate Catmull-Rom splajn, a pozicija monotoni kubni Hermiteov splajn [12]. Kod njega je tangenta u tački 0 kada susjedni pomaci imaju različit znak, a inače prosjek ograničen na tri puta manji pomak, pa splajn između dvije tačke ne izlazi iz njihovog raspona. S Catmull-Romom je kamera pri naglom spuštanju sa 12 m prebacila i ušla u tlo. To je otkrila provjera koju program radi prije ture: putanja se prođe u koracima od 0,02 s, a zraka između uzastopnih tačaka mora biti slobodna.

![Walkthrough noću (pogled 6) nakon 45 s mirovanja, 54 uzorka po pikselu, s HUD-om.](walkthrough_noc_hud.png){width=10.5cm}

## Proširenje scene za kretanje

Statična kamera scena 11 i 12 nikad ne gleda unazad, pa iza nje u početku nije bilo ničega. Za kretanje smo dodali nastavak bulevara do z = 300 m, s hotelima, palmama, lampama, autima i trećom raskrsnicom. Iza hotela su gradski blokovi na mreži od 34 m (Slika 5): zgrade od 12–38 m u prvim redovima i 18–85 m dalje, s 10–32% osvijetljenih prozora. Blokovi zaobilaze raskrsnice i podnožja nebodera. Sve to se dodaje na kraj generatora i samo uz zastavicu `walkable` (u `walkthrough` i `interactive`). Niz slučajnih brojeva za ostatak scene se ne mijenja, pa scene 11 i 12 ostaju bit po bit iste kao kad su izmjerene. Proširena scena ima 1.082.220 trouglova, 7594 četverougla, 25.177 kapsula, 928 sfera i 9998 uzorkovanih svjetala.

![Proširena scena odozgo: gradski blokovi iza hotela (640×360, 6 uzoraka po pikselu, s denoiserom).](prosireni_grad.png){width=9cm}

# Paralelizacija i provjere

Sve faze frejma su OpenMP petlje po redovima slike. Path tracing koristi `schedule(dynamic, 1)`, a G-buffer i reprojekcija `dynamic, 4`, jer redovi s nebom traju mnogo kraće od redova s mokrim asfaltom i staklom. Denoiser, razvlačenje i obrada sa ujednačenim radom koriste `static`. Warp se radi na glavnoj niti, između redova. Sve petlje imaju predznačenu varijablu petlje i `if(parallel)`, pa rade i sa OpenMP 2.0 u MSVC-u, a `--mode sequential` pokreće isti kod na jednoj niti.

Determinizam je zadržan iz ranijih faza. Svaki red na početku postavlja sjeme generatora iz broja frejma i broja reda (miješanje tipa *splitmix*), pa rezultat ne zavisi od toga koja nit renderuje red. Ostale faze samo čitaju ulazne nizove i pišu svaka u svoj piksel. U prozoru prekid renderovanja zavisi od trenutka kada korisnik pomjeri kameru, ali mjerenje (`--bench`) nema prekida i potpuno je ponovljivo. Redovno smo provjeravali:

- slike scena 1, 7 i 10 su identične osnovnoj liniji (SHA-256 c4a6df23…, 4bb71a6e…, dda8416d…);
- test kretanja `interactive --scene 10` (pet slika) daje iste slike kao prije ovih izmjena;
- scena 11 i walkthrough frejmovi (i s punom geometrijom) su isti sekvencijalno i sa OpenMP-om;
- build prolazi bez upozorenja.

# Mjerenja

Walkthrough ima ugrađeno mjerenje (`--bench`): let po cijeloj turi sa 240 frejmova u režimu kretanja, s vremenom svake faze. Sva četiri mjerenja u Tabeli 3 rađena su jedno za drugim na istom računaru (Apple M5, BVH4), s osvjetljenjem 480×270, dubinom 4 i svim pikselima u svakom frejmu.

| Geometrija | Način | ms po frejmu | G-buffer + reprojekcija | Path tracing | Denoiser | Razvlačenje | Obrada |
|---|---|---:|---:|---:|---:|---:|---:|
| puna | sekvencijalno | 1486,1 | 298,0 | 1072,8 | 42,2 | 21,5 | 51,6 |
| puna | OpenMP, 10 niti | 238,6 | 50,8 | 162,1 | 9,6 | 5,0 | 11,0 |
| pola | sekvencijalno | 1081,2 | 66,3 | 967,2 | 36,7 | – | 11,0 |
| pola | OpenMP, 10 niti | 199,3 | 13,6 | 172,1 | 10,2 | – | 3,4 |

: Vrijeme jednog frejma walkthrough-a pri kretanju, u milisekundama.

Ubrzanje je 6,23× s punom geometrijom i 5,43× s pola rezolucije. Puna geometrija košta oko 20% vremena frejma, uglavnom zbog četiri puta više primarnih zraka, a zauzvrat su ivice, natpisi i teksture oštri i pri kretanju. Ubrzanje s punom geometrijom je veće jer se G-buffer dobro dijeli među nitima (5,9×). Path tracing se dijeli najbolje (6,6×), jer je svaki uzorak nezavisan, a najslabije kratke faze s mnogo čitanja memorije (denoiser 4,4×, obrada 4,7×). Kao i u finalnom izvještaju, ubrzanje nije linearno, jer Apple M5 ima 4 jače i 6 slabijih jezgri.

U prozoru (960×540, adaptivna gustina piksela) filmska tura je s punom geometrijom imala 6,2 renderovana frejma u sekundi i prikaz od 48,4 fps, a sa svim na pola rezolucije 8,5 frejmova i 52,5 fps. Prva verzija pune geometrije imala je prikaz od samo 34 fps, jer glavna nit tokom G-buffera nije osvježavala prozor. Kada smo i tamo dodali opsluživanje prozora, prikaz se vratio na 48 fps. Razvlačenje smo ubrzali sa 12,9 na 4,6 ms preskakanjem susjeda s nultom težinom, a dvije serijske petlje obrade slike pretvorili u paralelne, bez promjene rezultata.

**Video.** Za prikaz rada napravili smo video od 24 s (1920×1080, 30 fps). Renderovan je kadar po kadar istim postupkom kao pri kretanju: geometrija 1920×1080, osvjetljenje 960×540, jedan uzorak po pikselu po kadru (Slika 6). Tura od 49,5 s je ubrzana oko dva puta. Svih 720 kadrova je renderovano za 953,6 s (1324,4 ms po kadru), pa video nije snimak uživo, i to piše u samom videu. Kadrove smo spojili u H.264 MP4 malim programom koji koristi Apple AVFoundation.

![Šest kadrova iz videa filmske ture: crveni auto i izlozi, skulptura, diner, let iznad bulevara, hoteli, neboder.](kadrovi_ture.png){width=11.5cm}

# Korištenje AI alata

Kod ove faze, mjerenja i ovaj izvještaj napravljeni su uz pomoć AI asistenta Claude (Claude Code, Anthropic). Tim je zadavao zahtjeve i smjer: kakva scena, šta treba popraviti (npr. prejak odsjaj sunca), da se doda kretanje i da geometrija pri kretanju bude u punoj rezoluciji. Tim je ocjenjivao slike i birao između varijanti. Asistent je pisao kod, pokretao mjerenja i provjere determinizma i predlagao tehnička rješenja. Sva mjerenja u izvještaju su stvarno izvršena na Apple M5 i nijedan broj nije procijenjen.

# Zaključak i naredni koraci

Od stanja nakon finalnog izvještaja projekat je dobio scenu reda veličine milion primitiva generisanu kodom, path tracer s direktnim uzorkovanjem sunca i hiljada neonskih cijevi i program za kretanje u realnom vremenu na CPU-u, s tehnikama iz savremenih igara. Raniji rezultati nisu pokvareni: stare scene daju iste slike, a paralelne verzije iste slike kao sekvencijalne.

Mjerenja pokazuju i šta je sljedeći korak. Čak i s 10 niti frejm pri kretanju traje oko 240 ms, a path tracing čini 68% tog vremena. Za 1920×1080 pri 30 fps trebalo bi 16 puta više piksela za 5 puta kraće vrijeme, tj. oko 80 puta brži path tracing. To je moguće samo na grafičkoj kartici, gdje svaki piksel može biti jedna nit, jer su uzorci međusobno nezavisni. Strukture su već pripremljene za prenos: BVH i tabele svjetala su ravni nizovi, a nebo i teksture deterministične funkcije bez generatora slučajnih brojeva. Na GPU se prirodno prenose i G-buffer, reprojekcija, denoiser i razvlačenje, jer rade piksel po piksel. `walkthrough --bench` daje ponovljivo mjerenje istog leta, pa će se CPU i GPU verzija moći direktno uporediti.
