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

// Esecuzione d'esempio: ./seq_renderer data/4096x4096/circles_10k.csv 4096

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

        if (!(ss >> c.x >> c.y >> c.z >> c.r
            >> c.R >> c.G >> c.B >> c.alpha)) {
            throw std::runtime_error("Riga CSV non valida");
        }

        circles.push_back(c);
    }

    return circles;
}

// Conversione dei valori RGB in valori interi tra 0 e 255 per poi avere l'immagine in formato PNG

unsigned char toByte(double value) {
    return static_cast<unsigned char>(
        std::lround(255.0 * std::clamp(value, 0.0, 1.0))
    );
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

    // Inizializzazione dell'immagine bianca

    const int W = std::stoi(argv[2]);
    const int H = W;

    std::vector<Pixel> image(
        static_cast<size_t>(W) * H,
        Pixel{1.0, 1.0, 1.0}
    );

    // Caricamento dei dati (i dati sono stati generati già ordinati per z, quindi non serve riordinarli)

    std::vector<Circle> circles = loadCircles(argv[1]);

    // Corpo del renderer

    const auto start = std::chrono::steady_clock::now();

    for (const Circle& c : circles) {

        // Bounding box
        const int xmin = std::max(0, static_cast<int>(std::floor(c.x - c.r)));
        const int xmax = std::min(W - 1, static_cast<int>(std::floor(c.x + c.r)));
        const int ymin = std::max(0, static_cast<int>(std::floor(c.y - c.r)));
        const int ymax = std::min(H - 1, static_cast<int>(std::floor(c.y + c.r)));

        // Rasterizzazione
        for (int y = ymin; y <= ymax; ++y) {
            for (int x = xmin; x <= xmax; ++x) {

                const double dx = x + 0.5 - c.x;
                const double dy = y + 0.5 - c.y;

                if (dx * dx + dy * dy <= c.r * c.r) {

                    Pixel& p = image[static_cast<size_t>(y) * W + x];

                    // Alpha blending
                    p.R = c.alpha * c.R + (1.0 - c.alpha) * p.R;
                    p.G = c.alpha * c.G + (1.0 - c.alpha) * p.G;
                    p.B = c.alpha * c.B + (1.0 - c.alpha) * p.B;
                }
            }
        }
    }

    const auto end = std::chrono::steady_clock::now();

    const double elapsed = std::chrono::duration<double>(end - start).count();
    std::cout << std::fixed << std::setprecision(6) << "Tempo di rendering: " << elapsed << " s\n";

    // Salvo l'immagine in PNG con nome giusto

    std::filesystem::path inputPath(argv[1]);
    std::string outputName = std::to_string(W) + "x" + std::to_string(H) + "_" + inputPath.stem().string() + ".png";
    std::filesystem::path outputPath = std::filesystem::path("src/renderer/seq_results") / outputName;
    savePNG(outputPath.string(), image, W, H);

    return 0;
}

























