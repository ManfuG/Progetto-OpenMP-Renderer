#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <png.h>
#include <cmath>
#include <filesystem>
#include <chrono>
#include <iomanip>
#include <omp.h>

// Il tipo di parallelismo implementato è il tile-level parallelism

// Esecuzione d'esempio: OMP_NUM_THREADS=4 ./par_renderer data/4096x4096/circles_10k.csv 4096 128

// Definizione della struttura dati per i cerchi e per le immagini

struct Circle {
    double x, y, z, R, G, B, alpha;
    int r;
};

struct Pixel {
    double R, G, B;
};

// Proprietà dei cerchi utilizzate durante il rendering

struct PreparedCircle {
    int x, y, r;
    int xmin, xmax, ymin, ymax;
    int txmin, txmax, tymin, tymax;
    double R, G, B, invAlpha;
};

// Funzione di lettura e scrittura del dataset

std::vector<Circle> loadCircles(const std::string& filename) {

    std::ifstream file(filename);
    std::vector<Circle> circles;
    std::string line;

    // Salta l'intestazione
    std::getline(file, line);

    while (std::getline(file, line)) {

        std::replace(line.begin(), line.end(), ',', ' ');
        std::istringstream ss(line);
        Circle c;

        ss >> c.x >> c.y >> c.z >> c.r >> c.R >> c.G >> c.B >> c.alpha;
        circles.push_back(c);
    }

    return circles;
}

// Conversione dei valori RGB in valori interi tra 0 e 255 per poi avere l'immagine in formato PNG

unsigned char toByte(double value) {
    return static_cast<unsigned char>(std::lround(255.0 * std::clamp(value, 0.0, 1.0)));
}

// Funzione di trasformazione immagine in formato PNG

void savePNG(const std::string& filename, const std::vector<Pixel>& image, int W, int H) {

    // Conversione RGB double -> RGB 8 bit
    std::vector<unsigned char> bytes;
    bytes.reserve(image.size() * 3);

    for (const Pixel& p : image) {
        bytes.push_back(toByte(p.R));
        bytes.push_back(toByte(p.G));
        bytes.push_back(toByte(p.B));
    }

    // Configurazione PNG
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    png.width = W;
    png.height = H;
    png.format = PNG_FORMAT_RGB;

    // Scrittura del file
    png_image_write_to_file(&png, filename.c_str(), 0, bytes.data(), 0, nullptr);
}

// Main del programma

int main(int argc, char* argv[]) {

    // Inizializzazione dell'immagine bianca e della grandezza dei tile

    const int W = std::stoi(argv[2]);
    const int H = W;
    const int TILE = std::stoi(argv[3]);

    std::vector<Pixel> image(static_cast<int>(W) * H, Pixel{1.0, 1.0, 1.0});

    // Caricamento dei dati (i dati sono stati generati già ordinati per z, quindi non serve riordinarli)

    std::vector<Circle> circles = loadCircles(argv[1]);
    const int N = circles.size();

    // Disabilitazione della gestione dinamica da parte del runtime di OpenMP

    omp_set_dynamic(0);

    // Corpo del renderer e inizio del clock

    const auto start = std::chrono::steady_clock::now();

    // Numero di tile lungo i due assi

    const int tilesX = (W + TILE - 1) / TILE;
    const int tilesY = (H + TILE - 1) / TILE;
    const int numTiles = tilesX * tilesY;

    // Precalcolo delle semi-larghezze del cerchio.

    int maxRadius = 0;
    for (const Circle& c : circles) {
        maxRadius = std::max(maxRadius, c.r);
    }

    std::vector<std::vector<int>> widths(maxRadius + 1);

    for (int r = 0; r <= maxRadius; ++r) {
        widths[r].resize(r + 1);
        for (int d = 0; d <= r; ++d) {
            widths[r][d] = static_cast<int>(std::sqrt(r * r - d * d));
        }
    }

    // Divisione dei cerchi in blocchi contigui per parallelizzare il preprocessing

    const int blocks = omp_get_max_threads();
    const int stride = numTiles + 16;
    std::vector<int> positions(blocks * stride, 0);
    std::vector<PreparedCircle> prepared(N);

    // Prima fase del preprocessing: precalcolo delle proprietà del cerchio e conteggio dei cerchi per tile

    #pragma omp parallel for schedule(static)
    for (int b = 0; b < blocks; ++b) {

        int* counts = positions.data() + b * stride;

        for (int i = N * b / blocks; i < N * (b + 1) / blocks; ++i) {

            const Circle& c = circles[i];
            PreparedCircle& p = prepared[i];

            // Conversione del centro nelle coordinate intere dei pixel
            p.x = static_cast<int>(c.x - 0.5);
            p.y = static_cast<int>(c.y - 0.5);
            p.r = c.r;

            // Bounding box del cerchio
            p.xmin = std::max(0, p.x - p.r);
            p.xmax = std::min(W - 1, p.x + p.r);
            p.ymin = std::max(0, p.y - p.r);
            p.ymax = std::min(H - 1, p.y + p.r);

            // Tile intersecati dalla bounding box
            p.txmin = p.xmin / TILE;
            p.txmax = p.xmax / TILE;
            p.tymin = p.ymin / TILE;
            p.tymax = p.ymax / TILE;

            // Valori costanti per l'alpha blending
            p.R = c.alpha * c.R;
            p.G = c.alpha * c.G;
            p.B = c.alpha * c.B;
            p.invAlpha = 1.0 - c.alpha;

            // Conteggio delle associazioni cerchio–tile
            for (int ty = p.tymin; ty <= p.tymax; ++ty) {
                for (int tx = p.txmin; tx <= p.txmax; ++tx) {
                    ++counts[ty * tilesX + tx];
                }
            }
        }
    }

    // Seconda fase del preprocessing: trasformazione conteggi sopra in posizioni di scrittura in vettore indices

    std::vector<int> offsets(numTiles + 1);
    int total = 0;

    for (int t = 0; t < numTiles; ++t) {

        offsets[t] = total;

        for (int b = 0; b < blocks; ++b) {
            int& pos = positions[b * stride + t];
            const int count = pos;
            pos = total;
            total += count;
        }
    }

    offsets[numTiles] = total;
    std::vector<int> indices(total);

    // Terza fase del preprocessing: inserimento parallelo degli indici dei cerchi nei tile

    #pragma omp parallel for schedule(static)
    for (int b = 0; b < blocks; ++b) {

        int* next = positions.data() + b * stride;

        for (int i = N * b / blocks; i < N * (b + 1) / blocks; ++i) {

            const PreparedCircle& c = prepared[i];

            for (int ty = c.tymin; ty <= c.tymax; ++ty) {
                for (int tx = c.txmin; tx <= c.txmax; ++tx) {
                    const int t = ty * tilesX + tx;
                    indices[next[t]++] = static_cast<int>(i);
                }
            }
        }
    }

    const auto preprocessingEnd = std::chrono::steady_clock::now();

    // Rendering tile-based con layout SoA locale e vettorializzazione SIMD

    const int capacity = std::min(TILE, W) * std::min(TILE, H);

    #pragma omp parallel
    {
        // Ogni thread ha tre buffer privati che riutilizza per tutti i suoi tile

        std::vector<double> red(capacity), green(capacity), blue(capacity);

        #pragma omp for schedule(dynamic, 1)
        for (int t = 0; t < numTiles; ++t) {

            // Coordinate e dimensioni effettive del tile
            const int x0 = (t % tilesX) * TILE;
            const int y0 = (t / tilesX) * TILE;
            const int tw = std::min(TILE, W - x0);
            const int th = std::min(TILE, H - y0);

            // Inizializzazione del tile bianco
            std::fill_n(red.data(), tw * th, 1.0);
            std::fill_n(green.data(), tw * th, 1.0);
            std::fill_n(blue.data(), tw * th, 1.0);

            // Elaborazione dei cerchi associati al tile (in ordine crescente di z)
            for (int k = offsets[t]; k < offsets[t + 1]; ++k) {

                const PreparedCircle& c = prepared[indices[k]];

                const int ymin = std::max(y0, c.ymin);
                const int ymax = std::min(y0 + th - 1, c.ymax);
                const int* halfWidths = widths[c.r].data();

                // Rasterizzazione per righe
                for (int y = ymin; y <= ymax; ++y) {

                    const int d = std::abs(y - c.y);
                    const int h = halfWidths[d];

                    // Intervallo di pixel del disco all'interno del tile
                    const int xmin = std::max(x0, c.x - h);
                    const int xmax = std::min(x0 + tw - 1, c.x + h);
                    const int row = (y - y0) * tw;

                    // Alpha blending vettorializzato sui soli pixel del disco
                    #pragma omp simd
                    for (int x = xmin - x0; x <= xmax - x0; ++x) {
                        red[row + x] = c.R + c.invAlpha * red[row + x];
                        green[row + x] = c.G + c.invAlpha * green[row + x];
                        blue[row + x] = c.B + c.invAlpha * blue[row + x];
                    }
                }
            }

            // Copia del tile dal layout SoA all'immagine globale (AoS)
            for (int y = 0; y < th; ++y) {
                for (int x = 0; x < tw; ++x) {
                    const int j = y * tw + x;
                    image[static_cast<int>(y0 + y) * W + x0 + x] = Pixel{red[j], green[j], blue[j]};
                }
            }
        }
    }

    // Stop del clock e calcolo dei vari tempi

    const auto end = std::chrono::steady_clock::now();
    const double preprocessing = std::chrono::duration<double>(preprocessingEnd - start).count();
    const double rasterization = std::chrono::duration<double>(end - preprocessingEnd).count();
    const double elapsed = std::chrono::duration<double>(end - start).count();

    std::cout << std::fixed << std::setprecision(6);
    std::cout << "Tempo di preprocessing: " << preprocessing << " s\n";
    std::cout << "Tempo di rasterizzazione: " << rasterization << " s\n";
    std::cout << "Tempo di rendering: " << elapsed << " s\n";

    // Salvo l'immagine in PNG con nome giusto (--no-png usato in fase di test per evitare il salvataggio tutte le volte)

    if (argc == 4 || std::string(argv[4]) != "--no-png") {

        std::filesystem::path inputPath(argv[1]);
        std::string outputName = std::to_string(W) + "x" + std::to_string(H) + "_" +
        inputPath.stem().string() + "_tile" + std::to_string(TILE) + ".png";
        std::filesystem::path outputDir("src/renderer/tile_optimized_results");
        std::filesystem::create_directories(outputDir);
        savePNG((outputDir / outputName).string(), image, W, H);
    }

    return 0;
}


























