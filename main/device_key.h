/*
 * device_key.h - clave de sesion derivada de la raiz de aprovisionamiento.
 *
 * Una sola raiz opaca (DEVICE_SEED) y la MAC del dispositivo generan la clave
 * AES-128 usada en ambas direcciones. No hay tablas por rol ni MACs fijas.
 */
#pragma once
#include <stdint.h>

void device_key_derive(const uint8_t seed[32], const uint8_t mac[6], uint8_t key[16]);
