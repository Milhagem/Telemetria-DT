#include <Arduino.h>

#include "INA.hpp"
#include "SD.hpp"
#include "status.hpp"


void setup() {

    Serial.begin(115200);

    // Dá tempo para o PlatformIO abrir o Serial Monitor
    delay(3000);

    Serial.println();
    Serial.println("==========================");
    Serial.println("=== BOOT ESP32-S3 ===");
    Serial.println("==========================");


    iniciarLEDs();

    // Estado inicial:
    // INA ainda não validado / gravação ainda não confirmada
    ledAmarelo();


    // ---------------- INA ----------------

    Serial.println("[MAIN] iniciando INA228...");

    bool inaOK = iniciarINA();

    if (inaOK) {
        Serial.println("[MAIN] INA228 reconhecido: OK");
    }
    else {

        Serial.println("[MAIN] INA228: FALHA");

        // Falha do INA é crítica
        ledVermelho();

        Serial.println("[MAIN] TaskINA: NAO INICIADA");
        Serial.println("=== SISTEMA NAO INICIADO ===");

        return;
    }


    // ---------------- SD ----------------

    Serial.println("[MAIN] iniciando SD...");

    bool sdOK = iniciarSD();

    if (sdOK) {
        Serial.println("[MAIN] SD reconhecido: OK");
    }
    else {
        Serial.println("[MAIN] SD: INDISPONIVEL");
    }


    // ---------------- TASK SD ----------------

    /*
     * A TaskSD é criada mesmo se o cartão não estiver
     * conectado, pois ela tenta recuperar o SD depois.
     */
    bool taskSD_OK = criarTaskSD();

    if (!taskSD_OK) {

        Serial.println("[MAIN] TaskSD: FALHA");

        ledVermelho();

        Serial.println("=== SISTEMA NAO INICIADO ===");

        return;
    }

    Serial.println("[MAIN] TaskSD: OK");


    // ---------------- TASK INA ----------------

    criarTaskINA();

    Serial.println("[MAIN] TaskINA: OK");


    Serial.println();
    Serial.println("==========================");
    Serial.println("=== SISTEMA INICIADO ===");
    Serial.println("==========================");
}


void loop() {

    // Aquisição e gravação são feitas pelas Tasks
    delay(1000);
}