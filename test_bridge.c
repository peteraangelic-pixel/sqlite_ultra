#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Ta struktura musi bitowo odpowiadać RecordFFI z Rusta
typedef struct {
    long long cols[6];
} RecordFFI;

// Informujemy C, że ta funkcja przyjdzie z zewnątrz (z Rusta)
extern void ultra_parallel_sort(RecordFFI* ptr, size_t len);

int main() {
    size_t n = 10000000; // 10 milionów rekordów
    printf("--- SQLITE ULTRA BRIDGE TEST ---\n");
    printf("Alokacja 10mln rekordow w C...\n");
    
    RecordFFI* data = malloc(n * sizeof(RecordFFI));
    if (!data) return 1;

    // Wypełniamy śmieciami do posortowania (od tyłu)
    for (size_t i = 0; i < n; i++) {
        for (int j = 0; j < 6; j++) {
            data[i].cols[j] = (long long)(n - i);
        }
    }

    printf("Wyzwalanie silnika Rusta (Rayon, 32 watki)...\n");
    
    // Mierzymy czas w C
    clock_t start = clock();
    
    // WYWOŁANIE RUSTA
    ultra_parallel_sort(data, n);
    
    clock_t end = clock();
    double cpu_time_used = ((double) (end - start)) / CLOCKS_PER_SEC;

    printf("ZAKONCZONO!\n");
    printf("Czas operacji z perspektywy C: %.4f sekundy\n", cpu_time_used);
    printf("Pierwszy element po sortowaniu: %lld\n", data[0].cols[0]);
    printf("--------------------------------\n");

    free(data);
    return 0;
} 