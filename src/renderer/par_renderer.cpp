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

        if (!(ss >> c.x >> c.y >> c.z >> c.r >> c.R >> c.G >> c.B >> c.alpha)) {
            throw std::runtime_error("Riga CSV non valida");
        }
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
    if (!png_image_write_to_file(&png, filename.c_str(), 0, bytes.data(), 0, nullptr)) {
        throw std::runtime_error(png.message);
    }
}

// Main del programma

int main(int, char* argv[]) {

    // Inizializzazione dell'immagine bianca e della grandezza dei tile

    const int W = std::stoi(argv[2]);
    const int H = W;
    const int TILE = std::stoi(argv[3]);

    std::vector<Pixel> image(static_cast<size_t>(W) * H, Pixel{1.0, 1.0, 1.0});

    // Caricamento dei dati (i dati sono stati generati già ordinati per z, quindi non serve riordinarli)

    std::vector<Circle> circles = loadCircles(argv[1]);

    // Corpo del renderer

    const auto start = std::chrono::steady_clock::now();

    // Numero di tile lungo i due assi

    const int tilesX = (W + TILE - 1) / TILE;
    const int tilesY = (H + TILE - 1) / TILE;
    const int numTiles = tilesX * tilesY;

    // Lista dei cerchi associati a ciascun tile

    std::vector<std::vector<int>> tileCircles(numTiles);

    // Preprocesso i dati per assegnare i cerchi ai tile

    for (size_t i = 0; i < circles.size(); ++i) {

        const Circle& c = circles[i];

        // Bounding box del cerchio
        const int xmin = std::max(0, static_cast<int>(std::floor(c.x - c.r)));
        const int xmax = std::min(W - 1, static_cast<int>(std::floor(c.x + c.r)));
        const int ymin = std::max(0, static_cast<int>(std::floor(c.y - c.r)));
        const int ymax = std::min(H - 1, static_cast<int>(std::floor(c.y + c.r)));

        if (xmin > xmax || ymin > ymax)
            continue;

        // Tile intersecati dalla bounding box
        const int txmin = xmin / TILE;
        const int txmax = xmax / TILE;
        const int tymin = ymin / TILE;
        const int tymax = ymax / TILE;

        for (int ty = tymin; ty <= tymax; ++ty) {
            for (int tx = txmin; tx <= txmax; ++tx) {

                const int t = ty * tilesX + tx;

                tileCircles[t].push_back(static_cast<int>(i));
            }
        }
    }

    // Tile-based rendering (dynamic perché il costo per ciascun tile potrebbe essere molto diverso)

    #pragma omp parallel for schedule(dynamic, 1)
    for (int t = 0; t < numTiles; ++t) {

        // Coordinate del tile
        const int tx = t % tilesX;
        const int ty = t / tilesX;

        const int tileXmin = tx * TILE;
        const int tileXmax = std::min(W - 1, tileXmin + TILE - 1);
        const int tileYmin = ty * TILE;
        const int tileYmax = std::min(H - 1, tileYmin + TILE - 1);

        // Elaborazione dei cerchi associati al tile
        for (int i : tileCircles[t]) {

            const Circle& c = circles[i];

            // Bounding box limitata al tile
            const int xmin = std::max(tileXmin, static_cast<int>(std::floor(c.x - c.r)));
            const int xmax = std::min(tileXmax, static_cast<int>(std::floor(c.x + c.r)));
            const int ymin = std::max(tileYmin, static_cast<int>(std::floor(c.y - c.r)));
            const int ymax = std::min(tileYmax, static_cast<int>(std::floor(c.y + c.r)));

            // Valori costanti per il cerchio
            const double r2 = static_cast<double>(c.r) * c.r;
            const double invAlpha = 1.0 - c.alpha;

            // Rasterizzazione
            for (int y = ymin; y <= ymax; ++y) {
                for (int x = xmin; x <= xmax; ++x) {

                    const double dx = x + 0.5 - c.x;
                    const double dy = y + 0.5 - c.y;

                    if (dx * dx + dy * dy <= r2) {

                        Pixel& p = image[static_cast<size_t>(y) * W + x];

                        // Alpha blending
                        p.R = c.alpha * c.R + invAlpha * p.R;
                        p.G = c.alpha * c.G + invAlpha * p.G;
                        p.B = c.alpha * c.B + invAlpha * p.B;
                    }
                }
            }
        }
    }

    const auto end = std::chrono::steady_clock::now();

    const double elapsed = std::chrono::duration<double>(end - start).count();
    std::cout << std::fixed << std::setprecision(6) << "Tempo di rendering: " << elapsed << " s\n";

    // Salvo l'immagine in PNG con nome giusto

    std::filesystem::path inputPath(argv[1]);
    std::string outputName = std::to_string(W) + "x" + std::to_string(H) + "_" +
                             inputPath.stem().string() + "_tile" + std::to_string(TILE) + ".png";
    std::filesystem::path outputPath = std::filesystem::path("src/renderer/par_results") / outputName;
    savePNG(outputPath.string(), image, W, H);

    return 0;
}


























