#include <Arduino.h>
#include "stm32f0xx.h"

static constexpr uint32_t APP_ADDR     = 0x08003000UL;
static constexpr uint32_t FLASH_END    = 0x0800F800UL; // wie im ESP32-Code
static constexpr uint32_t PAGE_SIZE    = 2048UL;       // 2 KB pro Page (STM32F072)
static constexpr uint32_t UART_BAUD    = 115200UL;
static constexpr uint32_t BOOT_WAIT_MS = 800UL;

static constexpr uint8_t CMD_SYNC  = 0xA0;
static constexpr uint8_t CMD_ERASE = 0xA1;
static constexpr uint8_t CMD_WRITE = 0xA2;
static constexpr uint8_t CMD_GO    = 0xA3;
static constexpr uint8_t RESP_ACK  = 0x79;
static constexpr uint8_t RESP_NACK = 0x1F;

/* --- USART3 auf PB10 (TX) / PB11 (RX), AF4 --- */
static void uart3_init(void) {
  RCC->AHBENR  |= RCC_AHBENR_GPIOBEN;
  RCC->APB1ENR |= RCC_APB1ENR_USART3EN;

  GPIOB->MODER &= ~((3UL << (10 * 2)) | (3UL << (11 * 2)));
  GPIOB->MODER |=  ((2UL << (10 * 2)) | (2UL << (11 * 2)));

  GPIOB->AFR[1] &= ~((0xFUL << 8) | (0xFUL << 12));
  GPIOB->AFR[1] |=  ((4UL   << 8) | (4UL   << 12));

  GPIOB->PUPDR &= ~(3UL << (11 * 2));
  GPIOB->PUPDR |=  (1UL << (11 * 2));

  USART3->CR1 = 0;
  USART3->BRR = (SystemCoreClock + (UART_BAUD / 2UL)) / UART_BAUD;
  USART3->CR1 = USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

static void uart3_write(uint8_t b) {
  while ((USART3->ISR & USART_ISR_TXE) == 0) {}
  USART3->TDR = b;
}

static bool uart3_read(uint8_t *out, uint32_t timeout_ms) {
  uint32_t start = HAL_GetTick();
  while ((USART3->ISR & USART_ISR_RXNE) == 0) {
    if (USART3->ISR & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE)) {
      USART3->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NCF;
    }
    if ((HAL_GetTick() - start) >= timeout_ms) return false;
  }
  *out = static_cast<uint8_t>(USART3->RDR & 0xFFU);
  return true;
}

/* --- Flash-Routinen --- */
static void flash_unlock(void) {
  if (FLASH->CR & FLASH_CR_LOCK) {
    FLASH->KEYR = 0x45670123UL;
    FLASH->KEYR = 0xCDEF89ABUL;
  }
}

static void flash_lock(void) {
  FLASH->CR |= FLASH_CR_LOCK;
}

static bool flash_erase_app(void) {
  flash_unlock();
  for (uint32_t addr = APP_ADDR; addr < FLASH_END; addr += PAGE_SIZE) {
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR |= FLASH_CR_PER;
    FLASH->AR  = addr;
    FLASH->CR |= FLASH_CR_STRT;
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR &= ~FLASH_CR_PER;
    if (FLASH->SR & (FLASH_SR_PGERR | FLASH_SR_WRPERR)) {
      flash_lock();
      return false;
    }
  }
  flash_lock();
  return true;
}

static bool flash_write_block(uint32_t addr, const uint8_t *buf, uint8_t len) {
  if (addr < APP_ADDR || (addr + len) > FLASH_END || (len & 1U) != 0) return false;
  flash_unlock();
  for (uint8_t i = 0; i < len; i += 2) {
    uint16_t hw = static_cast<uint16_t>(buf[i]) |
                  (static_cast<uint16_t>(buf[i + 1]) << 8);
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR |= FLASH_CR_PG;
    *reinterpret_cast<volatile uint16_t *>(addr + i) = hw;
    while (FLASH->SR & FLASH_SR_BSY) {}
    FLASH->CR &= ~FLASH_CR_PG;
    if (*reinterpret_cast<volatile uint16_t *>(addr + i) != hw) {
      flash_lock();
      return false;
    }
  }
  flash_lock();
  return true;
}

static void jump_to_app(void) {
  uint32_t sp = *reinterpret_cast<volatile uint32_t *>(APP_ADDR);
  uint32_t pc = *reinterpret_cast<volatile uint32_t *>(APP_ADDR + 4);

  __disable_irq();
  SysTick->CTRL = 0;
  SysTick->LOAD = 0;
  SysTick->VAL  = 0;
  NVIC->ICER[0] = 0xFFFFFFFFUL;
  NVIC->ICPR[0] = 0xFFFFFFFFUL;

  volatile uint32_t *src = reinterpret_cast<volatile uint32_t *>(APP_ADDR);
  volatile uint32_t *dst = reinterpret_cast<volatile uint32_t *>(0x20000000UL);
  for (uint32_t i = 0; i < 48U; ++i) dst[i] = src[i];
  __HAL_RCC_SYSCFG_CLK_ENABLE();
  __HAL_SYSCFG_REMAPMEMORY_SRAM();

  HAL_DeInit();
  __DSB();
  __ISB();

  __set_MSP(sp);
  __enable_irq();

  reinterpret_cast<void (*)()>(pc)();
  while (1) {}
}

int main(void) {
  HAL_Init();
  uart3_init();

  // Kurz warten, ob der ESP32-C3 Sync (0xA0) sendet
  bool stay_in_bl = false;
  uint32_t start = HAL_GetTick();
  while ((HAL_GetTick() - start) < BOOT_WAIT_MS) {
    uint8_t b = 0;
    if (uart3_read(&b, 10) && b == CMD_SYNC) {
      uart3_write(RESP_ACK);
      stay_in_bl = true;
      break;
    }
  }

  if (stay_in_bl) {
    uint8_t hdr[5];
    uint8_t chunk[64];
    while (true) {
      uint8_t cmd = 0;
      if (!uart3_read(&cmd, 10000)) break;

      if (cmd == CMD_SYNC) {
        uart3_write(RESP_ACK);
      } else if (cmd == CMD_ERASE) {
        uart3_write(flash_erase_app() ? RESP_ACK : RESP_NACK);
      } else if (cmd == CMD_WRITE) {
        bool ok = true;
        uint8_t csum = 0;
        for (int i = 0; i < 5 && ok; ++i) {
          ok = uart3_read(&hdr[i], 2000);
          csum ^= hdr[i];
        }
        uint32_t addr = (static_cast<uint32_t>(hdr[0]) << 24) |
                        (static_cast<uint32_t>(hdr[1]) << 16) |
                        (static_cast<uint32_t>(hdr[2]) << 8)  |
                        static_cast<uint32_t>(hdr[3]);
        uint8_t len = hdr[4];
        if (!ok || len > 64) { uart3_write(RESP_NACK); continue; }

        for (uint8_t i = 0; i < len && ok; ++i) {
          ok = uart3_read(&chunk[i], 2000);
          csum ^= chunk[i];
        }
        uint8_t rx_csum = 0;
        if (!ok || !uart3_read(&rx_csum, 2000) || rx_csum != csum) {
          uart3_write(RESP_NACK);
          continue;
        }
        uart3_write(flash_write_block(addr, chunk, len) ? RESP_ACK : RESP_NACK);
      } else if (cmd == CMD_GO) {
        uart3_write(RESP_ACK);
        HAL_Delay(20);
        NVIC_SystemReset();
      } else {
        uart3_write(RESP_NACK);
      }
    }
  }

  jump_to_app();
  while (1) {}
}