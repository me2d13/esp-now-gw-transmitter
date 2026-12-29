#include "crypto.h"
#include <Arduino.h>
#include "config.h"
#include "aes.hpp"  // tiny-AES library
#include "logger.h"


byte key[32] = CRYPTO_KEY;

// **AES-CTR Decrypt (Extract IV & Ciphertext)**
// decryptedText needs room for encryptedLen - 15 bytes. Returns false if there is no content.
bool aes_decrypt(uint8_t* encryptedMsg, int encryptedLen, char* decryptedText) {
    if (encryptedLen <= 16) return false;

    uint8_t iv[16];
    memcpy(iv, encryptedMsg, 16);  // Extract IV

    int cipherLen = encryptedLen - 16;
    struct AES_ctx ctx;
    AES_init_ctx_iv(&ctx, key, iv);
    AES_CTR_xcrypt_buffer(&ctx, encryptedMsg + 16, cipherLen);

    memcpy(decryptedText, encryptedMsg + 16, cipherLen);
    decryptedText[cipherLen] = '\0';  // Null-terminate string
    return true;
}

// **AES-CTR Encrypt and Pack (IV + Ciphertext)**
int aes_encrypt(const char* plainText, uint8_t* encryptedMsg, int maxSize) {
    int len = strlen(plainText);
    if (len + 16 > maxSize) return -1;  // Ensure it fits within ESP-NOW size

    uint8_t iv[16];
    // Hardware random generator. A repeated IV would let a listener decrypt messages.
    esp_fill_random(iv, sizeof(iv));

    struct AES_ctx ctx;
    AES_init_ctx_iv(&ctx, key, iv);
    AES_CTR_xcrypt_buffer(&ctx, (uint8_t*)plainText, len);

    // **Pack IV + Ciphertext into one message**
    memcpy(encryptedMsg, iv, 16);
    memcpy(encryptedMsg + 16, plainText, len);

    return len + 16;  // Total size (IV + Ciphertext)
}

int messageToByteArray(const char* charArray, byte* byteArray, bool encrypt, int maxLength) {
    const int length = strlen(charArray);
    const int overhead = encrypt ? 16 : 1; // IV or terminating zero
    if (length + overhead > maxLength) {
        logPrintf("[TRANS] ERROR: Message too long - %d, max %d bytes allowed\n", length, maxLength - overhead);
        return -1;
    }
    if (encrypt) {
        return aes_encrypt(charArray, byteArray, maxLength);
    }
    memcpy(byteArray, charArray, length + 1);
    return length + 1;
}
