#ifndef CRYPTO_H
#define CRYPTO_H
#include <Arduino.h>

bool aes_decrypt(uint8_t* encryptedMsg, int encryptedLen, char* decryptedText);
int aes_encrypt(const char* plainText, uint8_t* encryptedMsg, int maxSize);
int messageToByteArray(const char* charArray, byte* byteArray, bool encrypt, int maxLength = 250);

#endif // CRYPOT_H
