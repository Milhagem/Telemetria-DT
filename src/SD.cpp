#include "SD.hpp"

#include <SD.h>
#include <SPI.h>
#include <string.h>

#include "dados.hpp"
#include "queues.hpp"
#include "status.hpp"


// ============================================================
// DEBUG
// ============================================================

#define SD_DEBUG 1

#if SD_DEBUG
    #define DBG_PRINTF(...) Serial.printf(__VA_ARGS__)
#else
    #define DBG_PRINTF(...) do {} while (0)
#endif


// ============================================================
// CONFIGURAÇÕES
// ============================================================

static constexpr const char* PASTA_LOG = "/telemetria";


// Pinos SPI do microSD
static constexpr uint8_t PIN_SD_CS   = 13;
static constexpr uint8_t PIN_SD_SCK  = 11;
static constexpr uint8_t PIN_SD_MISO = 10;
static constexpr uint8_t PIN_SD_MOSI = 12;


// Frequência SPI
static constexpr uint32_t SD_FREQ_HZ = 10000000;


// Intervalos
static constexpr uint32_t INTERVALO_FLUSH_MS = 1000;
static constexpr uint32_t INTERVALO_RETRY_MS = 2000;


// Queue SD
static constexpr UBaseType_t TAM_QUEUE_SD = 1024;


// Task SD
static constexpr uint8_t PRIORIDADE_TASK_SD = 2;
static constexpr uint32_t STACK_TASK_SD = 6144;


// Formato da amostra
static constexpr size_t TAM_AMOSTRA = 24;


// Buffer
static constexpr size_t AMOSTRAS_POR_BLOCO = 256;

static constexpr size_t TAM_BUFFER =
    TAM_AMOSTRA * AMOSTRAS_POR_BLOCO;


// Confirma que o formato continua tendo 24 bytes
static_assert(
    sizeof(uint64_t) + 4 * sizeof(float) == TAM_AMOSTRA,
    "Amostra deve ter 24 bytes"
);


// ============================================================
// ESTADO
// ============================================================

static SPIClass spiSD(FSPI);

static File arquivo;


static bool spiIniciado = false;

static bool cartaoOk = false;

static bool gravacaoConfirmada = false;


// Buffer de escrita
static uint8_t buffer[TAM_BUFFER];

static size_t usado = 0;


// ============================================================
// SERIALIZAÇÃO
// ============================================================

static void serializarAmostra(
    const Amostra& a,
    uint8_t* destino
) {

    memcpy(
        destino,
        &a.tempo_us,
        8
    );

    memcpy(
        destino + 8,
        &a.corrente_A,
        4
    );

    memcpy(
        destino + 12,
        &a.tensao_V,
        4
    );

    memcpy(
        destino + 16,
        &a.potencia_W,
        4
    );

    memcpy(
        destino + 20,
        &a.energia_J,
        4
    );
}


// ============================================================
// ARQUIVO
// ============================================================

static bool abrirNovoArquivo() {

    char nome[64];


    for (uint16_t i = 0; i < 1000; i++) {

        snprintf(
            nome,
            sizeof(nome),
            "%s/log_%03u.bin",
            PASTA_LOG,
            i
        );


        // Procura o primeiro número de arquivo disponível
        if (!SD.exists(nome)) {

            arquivo = SD.open(
                nome,
                FILE_WRITE
            );


            if (!arquivo) {

                DBG_PRINTF(
                    "[SD] falha ao abrir arquivo\n"
                );

                return false;
            }


            DBG_PRINTF(
                "[SD] gravando em %s\n",
                nome
            );


            return true;
        }
    }


    DBG_PRINTF(
        "[SD] limite de arquivos atingido\n"
    );


    return false;
}


// ============================================================
// MONTAGEM DO CARTÃO
// ============================================================

static bool montarCartao() {

    // Inicializa SPI apenas uma vez
    if (!spiIniciado) {

        spiSD.begin(
            PIN_SD_SCK,
            PIN_SD_MISO,
            PIN_SD_MOSI,
            PIN_SD_CS
        );


        spiIniciado = true;
    }


    // Tenta montar o cartão
    if (!SD.begin(
        PIN_SD_CS,
        spiSD,
        SD_FREQ_HZ
    )) {

        cartaoOk = false;

        return false;
    }


    // Se chegou aqui, o cartão foi reconhecido
    DBG_PRINTF(
        "[SD] cartao reconhecido\n"
    );


    // Cria a pasta se ainda não existir
    if (!SD.exists(PASTA_LOG)) {

        if (!SD.mkdir(PASTA_LOG)) {

            DBG_PRINTF(
                "[SD] falha ao criar pasta\n"
            );


            SD.end();

            cartaoOk = false;


            return false;
        }
    }


    // Cria novo arquivo
    if (!abrirNovoArquivo()) {

        DBG_PRINTF(
            "[SD] falha ao criar arquivo\n"
        );


        SD.end();

        cartaoOk = false;


        return false;
    }


    // Reseta buffer
    usado = 0;


    cartaoOk = true;

    gravacaoConfirmada = false;


    // Ainda não houve escrita real
    ledAmarelo();


    return true;
}


// ============================================================
// INICIALIZAÇÃO DO SD
// ============================================================

bool iniciarSD() {

    // Cria queue apenas uma vez
    if (queueSD == nullptr) {

        queueSD = xQueueCreate(
            TAM_QUEUE_SD,
            sizeof(Amostra)
        );


        if (queueSD == nullptr) {

            DBG_PRINTF(
                "[SD] falha ao criar queueSD\n"
            );


            return false;
        }
    }


    // Tenta montar cartão
    if (!montarCartao()) {

        DBG_PRINTF(
            "[SD] cartao indisponivel\n"
        );


        ledAmarelo();


        return false;
    }


    return true;
}


// ============================================================
// FALHA DO CARTÃO
// ============================================================

static void marcarFalhaCartao() {

    cartaoOk = false;

    gravacaoConfirmada = false;


    arquivo.close();

    SD.end();


    // Dados ainda no buffer são descartados
    usado = 0;


    ledAmarelo();


    DBG_PRINTF(
        "[SD] cartao indisponivel\n"
    );
}


// ============================================================
// GRAVAÇÃO DO BUFFER
// ============================================================

static bool descarregarBuffer() {

    // Nada para escrever
    if (usado == 0) {

        return true;
    }


    // Cartão não disponível
    if (!cartaoOk) {

        return false;
    }


    // Escreve o bloco no arquivo
    size_t escrito = arquivo.write(
        buffer,
        usado
    );


    // Confirma se todos os bytes foram escritos
    if (escrito != usado) {

        DBG_PRINTF(
            "[SD] erro de escrita\n"
        );


        marcarFalhaCartao();


        return false;
    }


    // Buffer foi gravado
    usado = 0;


    /*
     * A primeira escrita real foi concluída.
     *
     * Só agora consideramos que o sistema
     * está realmente gravando no cartão.
     */
    if (!gravacaoConfirmada) {

        gravacaoConfirmada = true;


        ledVerde();


        DBG_PRINTF(
            "[SD] gravacao confirmada\n"
        );
    }


    return true;
}


// ============================================================
// TASK SD
// ============================================================

static void taskSD(void* parametro) {

    Amostra amostra;


    TickType_t ultimoFlush =
        xTaskGetTickCount();


    TickType_t ultimoRetry = 0;


    while (true) {

        /*
         * Espera uma amostra da TaskINA.
         *
         * Timeout de 100 ms para permitir que
         * a Task também faça flush e retry.
         */
        if (
            xQueueReceive(
                queueSD,
                &amostra,
                pdMS_TO_TICKS(100)
            ) == pdTRUE
        ) {

            if (cartaoOk) {

                /*
                 * Se a próxima amostra não couber,
                 * grava primeiro o buffer atual.
                 */
                if (
                    usado + TAM_AMOSTRA >
                    TAM_BUFFER
                ) {

                    descarregarBuffer();
                }


                /*
                 * Verifica novamente porque uma
                 * falha pode ter ocorrido durante
                 * descarregarBuffer().
                 */
                if (cartaoOk) {

                    serializarAmostra(
                        amostra,
                        buffer + usado
                    );


                    usado += TAM_AMOSTRA;
                }
            }
        }


        TickType_t agora =
            xTaskGetTickCount();


        // ====================================================
        // FLUSH PERIÓDICO
        // ====================================================

        if (
            cartaoOk &&
            agora - ultimoFlush >=
            pdMS_TO_TICKS(INTERVALO_FLUSH_MS)
        ) {

            /*
             * Primeiro transfere o nosso buffer
             * para o File.
             */
            if (descarregarBuffer()) {

                /*
                 * Depois força os dados pendentes
                 * da biblioteca para o cartão.
                 */
                arquivo.flush();
            }


            ultimoFlush = agora;
        }


        // ====================================================
        // RETRY DO CARTÃO
        // ====================================================

        if (
            !cartaoOk &&
            agora - ultimoRetry >=
            pdMS_TO_TICKS(INTERVALO_RETRY_MS)
        ) {

            ultimoRetry = agora;


            /*
             * Tenta detectar novamente o cartão.
             *
             * Se ele foi removido e recolocado,
             * será aberto um NOVO arquivo.
             */
            if (montarCartao()) {

                DBG_PRINTF(
                    "[SD] cartao recuperado\n"
                );


                ultimoFlush = agora;
            }
        }
    }
}


// ============================================================
// CRIAÇÃO DA TASK
// ============================================================

bool criarTaskSD() {

    if (queueSD == nullptr) {

        return false;
    }


    BaseType_t resultado =
        xTaskCreate(
            taskSD,
            "Task SD",
            STACK_TASK_SD,
            nullptr,
            PRIORIDADE_TASK_SD,
            nullptr
        );


    return resultado == pdPASS;
}