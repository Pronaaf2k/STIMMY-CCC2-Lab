#include "stm32f1xx_hal.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../stimmy_protocol.h"

#ifdef OLED_ONLY_TEST
#define OLED_TEST 1
#define OLED_CLOCK_HZ 40000U
#define OLED_HALF_PERIOD_US 13U
#define OLED_FRAME_INTERVAL 2000U
#else
#define OLED_TEST 0
#define OLED_CLOCK_HZ 40000U
#define OLED_HALF_PERIOD_US 13U
#define OLED_FRAME_INTERVAL 250U
#endif

typedef struct { GPIO_TypeDef *port; uint16_t mask; } Pin;
typedef struct {
    Pin trigger, echo;
    int distance, threshold, pending;
    int speed;
    uint32_t measured_at;
    uint32_t near_ms;
    int32_t hits;
    int minimum;
    uint8_t digits;
    bool armed, valid, near, invalid_entry, motion_valid;
} Zone;

static Zone zones[2] = {
    { .trigger = {GPIOA, GPIO_PIN_0}, .echo = {GPIOA, GPIO_PIN_10}, .threshold = 25, .armed = true },
    { .trigger = {GPIOB, GPIO_PIN_5}, .echo = {GPIOB, GPIO_PIN_4}, .threshold = 25, .armed = true }
};
static const Pin rows[8] = {
    {GPIOA, GPIO_PIN_5}, {GPIOA, GPIO_PIN_6}, {GPIOA, GPIO_PIN_7}, {GPIOB, GPIO_PIN_0},
    {GPIOB, GPIO_PIN_8}, {GPIOB, GPIO_PIN_9}, {GPIOB, GPIO_PIN_15}, {GPIOA, GPIO_PIN_8}
};
static const Pin cols[4] = {
    {GPIOB, GPIO_PIN_1}, {GPIOB, GPIO_PIN_12}, {GPIOB, GPIO_PIN_13}, {GPIOB, GPIO_PIN_14}
};
static const Pin dht = {GPIOA, GPIO_PIN_4};
static const Pin led = {GPIOC, GPIO_PIN_13};
/* Scanned GPIO order for the user's keypad ribbon. Both keypad ports accept this order. */
static const char keys[4][4] = {
    {'D','C','A','B'},
    {'#','9','3','6'},
    {'0','8','2','5'},
    {'*','7','1','4'}
};
static I2C_HandleTypeDef bus1, bus2;
static TIM_HandleTypeDef servo_timer;
static UART_HandleTypeDef iot_uart;
static DMA_HandleTypeDef iot_rx_dma;
static volatile uint8_t iot_rx_buffer[512];
static bool iot_ready;
static bool climate_valid;
static int temperature, humidity;
static bool climate_armed, climate_alarm, temperature_alarm, humidity_alarm;
static int temperature_limit = 32, humidity_limit = 75;
static int temp_min = -1, temp_max = -1, hum_min = -1, hum_max = -1;
static int profile = PROFILE_SECURITY;
static uint32_t cycles_per_us;
static int32_t test_id;
static enum StimmyTestStatus test_status;
static uint32_t test_started;
static unsigned test_checks;

static void start_self_test(void) {
    test_id = test_id == INT32_MAX ? 1 : test_id + 1;
    test_started = HAL_GetTick();
    test_checks = 0;
    test_status = TEST_RUNNING;
}

static void check_test(unsigned check) {
    if (test_status == TEST_RUNNING) test_checks |= check;
}

static unsigned test_seconds(uint32_t now) {
    if (test_status != TEST_RUNNING) return 0;
    uint32_t elapsed = now - test_started;
    if (elapsed >= STIMMY_TEST_SECONDS * 1000U) {
        test_status = TEST_COMPLETE;
        return 0;
    }
    return STIMMY_TEST_SECONDS - elapsed / 1000U;
}

static void configure_pin(Pin pin, uint32_t mode, uint32_t pull) {
    GPIO_InitTypeDef config = {0};
    config.Pin = pin.mask;
    config.Mode = mode;
    config.Pull = pull;
    config.Speed = pin.port == GPIOC ? GPIO_SPEED_FREQ_LOW : GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(pin.port, &config);
}
static void write_pin(Pin pin, bool high) { HAL_GPIO_WritePin(pin.port, pin.mask, high ? GPIO_PIN_SET : GPIO_PIN_RESET); }
static bool read_pin(Pin pin) { return HAL_GPIO_ReadPin(pin.port, pin.mask) == GPIO_PIN_SET; }
static void wait_us(uint32_t us) {
    uint32_t start = DWT->CYCCNT;
    while ((uint32_t)(DWT->CYCCNT - start) < us * cycles_per_us) {}
}
static bool wait_level(Pin pin, bool high, uint32_t timeout) {
    uint32_t start = DWT->CYCCNT;
    while (read_pin(pin) != high) {
        if ((uint32_t)(DWT->CYCCNT - start) >= timeout * cycles_per_us) return false;
    }
    return true;
}
static void fatal(void) {
    __HAL_RCC_GPIOC_CLK_ENABLE();
    configure_pin(led, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
    write_pin(led, false);
    while (1) {}
}

void SysTick_Handler(void) { HAL_IncTick(); }

static void clock_init(void) {
    RCC_OscInitTypeDef oscillator = {0};
    oscillator.OscillatorType = RCC_OSCILLATORTYPE_HSI;
    oscillator.HSIState = RCC_HSI_ON;
    oscillator.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    oscillator.PLL.PLLState = RCC_PLL_ON;
    oscillator.PLL.PLLSource = RCC_PLLSOURCE_HSI_DIV2;
    oscillator.PLL.PLLMUL = RCC_PLL_MUL16;
    if (HAL_RCC_OscConfig(&oscillator) != HAL_OK) fatal();
    RCC_ClkInitTypeDef clock = {0};
    clock.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clock.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clock.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clock.APB1CLKDivider = RCC_HCLK_DIV2;
    clock.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clock, FLASH_LATENCY_2) != HAL_OK) fatal();
    cycles_per_us = HAL_RCC_GetHCLKFreq() / 1000000;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

static void gpio_init(void) {
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_AFIO_CLK_ENABLE();
    /* Release PB4 from JTAG for the 5 V-tolerant ECHO input; keep SWD enabled. */
    __HAL_AFIO_REMAP_SWJ_NOJTAG();
    write_pin(led, true);
    configure_pin(led, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
    for (unsigned i = 0; i < 2; i++) {
        write_pin(zones[i].trigger, false);
        configure_pin(zones[i].trigger, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
        configure_pin(zones[i].echo, GPIO_MODE_INPUT, GPIO_NOPULL);
    }
    configure_pin(dht, GPIO_MODE_INPUT, GPIO_PULLUP);
    for (unsigned i = 0; i < 8; i++) {
        write_pin(rows[i], true);
        configure_pin(rows[i], GPIO_MODE_OUTPUT_OD, GPIO_NOPULL);
    }
    for (unsigned i = 0; i < 4; i++) configure_pin(cols[i], GPIO_MODE_INPUT, GPIO_PULLUP);
}

/* USART2 uses PA2 TX and PA3 RX at 3.3 V. DMA keeps receiving commands
 * during the timing-sensitive DHT11 read, without interrupting it. */
static void iot_init(void) {
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();
    configure_pin((Pin){GPIOA, GPIO_PIN_2}, GPIO_MODE_AF_PP, GPIO_NOPULL);
    configure_pin((Pin){GPIOA, GPIO_PIN_3}, GPIO_MODE_INPUT, GPIO_PULLUP);
    iot_uart.Instance = USART2;
    iot_uart.Init.BaudRate = STIMMY_BAUD;
    iot_uart.Init.WordLength = UART_WORDLENGTH_8B;
    iot_uart.Init.StopBits = UART_STOPBITS_1;
    iot_uart.Init.Parity = UART_PARITY_NONE;
    iot_uart.Init.Mode = UART_MODE_TX_RX;
    iot_uart.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    iot_uart.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&iot_uart) != HAL_OK) return;

    iot_rx_dma.Instance = DMA1_Channel6;
    iot_rx_dma.Init.Direction = DMA_PERIPH_TO_MEMORY;
    iot_rx_dma.Init.PeriphInc = DMA_PINC_DISABLE;
    iot_rx_dma.Init.MemInc = DMA_MINC_ENABLE;
    iot_rx_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    iot_rx_dma.Init.MemDataAlignment = DMA_MDATAALIGN_BYTE;
    iot_rx_dma.Init.Mode = DMA_CIRCULAR;
    iot_rx_dma.Init.Priority = DMA_PRIORITY_MEDIUM;
    if (HAL_DMA_Init(&iot_rx_dma) != HAL_OK) return;
    if (HAL_DMA_Start(&iot_rx_dma, (uint32_t)&USART2->DR,
                      (uint32_t)iot_rx_buffer, sizeof(iot_rx_buffer)) != HAL_OK) return;
    SET_BIT(USART2->CR3, USART_CR3_DMAR);
    iot_ready = true;
}

void HAL_I2C_MspInit(I2C_HandleTypeDef *bus) {
    if (bus->Instance == I2C1) {
        __HAL_RCC_I2C1_CLK_ENABLE();
        configure_pin((Pin){GPIOB, GPIO_PIN_6 | GPIO_PIN_7}, GPIO_MODE_AF_OD, GPIO_NOPULL);
    } else {
        __HAL_RCC_I2C2_CLK_ENABLE();
        configure_pin((Pin){GPIOB, GPIO_PIN_10 | GPIO_PIN_11}, GPIO_MODE_AF_OD, GPIO_NOPULL);
    }
}
static void i2c_init(I2C_HandleTypeDef *bus, I2C_TypeDef *instance) {
    bus->Instance = instance;
    bus->Init.ClockSpeed = OLED_CLOCK_HZ;
    bus->Init.DutyCycle = I2C_DUTYCYCLE_2;
    bus->Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    bus->Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    bus->Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    bus->Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    if (HAL_I2C_Init(bus) != HAL_OK) fatal();
}

/* Optional actuator. PA9 presents a 50 Hz pulse even when no servo is present. */
static void servo_init(void) {
    __HAL_RCC_TIM1_CLK_ENABLE();
    configure_pin((Pin){GPIOA, GPIO_PIN_9}, GPIO_MODE_AF_PP, GPIO_NOPULL);
    servo_timer.Instance = TIM1;
    servo_timer.Init.Prescaler = 63;
    servo_timer.Init.CounterMode = TIM_COUNTERMODE_UP;
    servo_timer.Init.Period = 19999;
    servo_timer.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    if (HAL_TIM_PWM_Init(&servo_timer) != HAL_OK) fatal();
    TIM_OC_InitTypeDef output = {0};
    output.OCMode = TIM_OCMODE_PWM1;
    output.Pulse = 1500;
    output.OCPolarity = TIM_OCPOLARITY_HIGH;
    output.OCFastMode = TIM_OCFAST_DISABLE;
    if (HAL_TIM_PWM_ConfigChannel(&servo_timer, &output, TIM_CHANNEL_2) != HAL_OK) fatal();
    if (HAL_TIM_PWM_Start(&servo_timer, TIM_CHANNEL_2) != HAL_OK) fatal();
}

static uint32_t sound_speed_mm_s(void) {
    return climate_valid ? (uint32_t)(331300 + 606 * temperature) : 343000U;
}

/* HC-SR04 pulse duration in microseconds, with finite timeouts. */
static void measure_zone(Zone *zone) {
    bool previous_valid = zone->valid;
    bool previous_near = zone->near;
    int previous_distance = zone->distance;
    uint32_t previous_time = zone->measured_at;
    zone->valid = false;
    zone->motion_valid = false;
    zone->speed = 0;
    if (!wait_level(zone->echo, false, 3000)) { zone->near = false; return; }
    write_pin(zone->trigger, true);
    wait_us(12);
    write_pin(zone->trigger, false);
    if (!wait_level(zone->echo, true, 4000)) { zone->near = false; return; }
    uint32_t start = DWT->CYCCNT;
    if (!wait_level(zone->echo, false, 30000)) { zone->near = false; return; }
    uint32_t us = (uint32_t)(DWT->CYCCNT - start) / cycles_per_us;
    /* Speed of sound in mm/s, adjusted by the shared temperature when valid. */
    uint32_t speed_mm_s = sound_speed_mm_s();
    zone->distance = (int)(((uint64_t)us * speed_mm_s + 10000000ULL) / 20000000ULL);
    zone->valid = zone->distance >= 2 && zone->distance <= 400;
    zone->near = zone->valid && zone->distance <= zone->threshold + (zone->near ? 3 : 0);
    zone->measured_at = HAL_GetTick();
    uint32_t elapsed = zone->measured_at - previous_time;
    if (zone->valid) {
        if (!zone->minimum || zone->distance < zone->minimum) zone->minimum = zone->distance;
        if (zone->near && !previous_near && zone->hits < INT32_MAX) ++zone->hits;
        if (zone->near && previous_near && previous_valid && elapsed <= 600U &&
            zone->near_ms <= UINT32_MAX - elapsed) zone->near_ms += elapsed;
    }
    if (zone->valid && previous_valid && elapsed >= 50U && elapsed <= 600U) {
        int delta = zone->distance - previous_distance;
        zone->motion_valid = true;
        if (delta <= -3 || delta >= 3) zone->speed = delta * 1000 / (int)elapsed;
    }
}

typedef enum { PASS_WAIT_CLEAR, PASS_READY, PASS_FIRST_A, PASS_FIRST_B,
               PASS_A_TO_B, PASS_B_TO_A } PassageState;
static PassageState passage_state;
static bool passage_first_released, count_mode;
static uint8_t passage_clear_samples;
static uint32_t passage_since;
static int32_t entries, exits;

static void passage_rearm(void) {
    passage_state = PASS_WAIT_CLEAR;
    passage_clear_samples = 0;
    passage_first_released = false;
}

/* A sequential pair of nearby beams counts one complete passage. Invalid
 * readings, simultaneous starts, reversals and timeouts cancel the sequence. */
static void passage_update(uint32_t now) {
    if (!count_mode || !zones[0].valid || !zones[1].valid) { passage_rearm(); return; }
    bool a = zones[0].near, b = zones[1].near;
    bool clear = !a && !b;
    if (passage_state == PASS_WAIT_CLEAR) {
        if (clear) {
            if (++passage_clear_samples >= 2U) passage_state = PASS_READY;
        } else passage_clear_samples = 0;
        return;
    }
    if (passage_state == PASS_READY) {
        if (a && b) passage_rearm();
        else if (a || b) {
            passage_state = a ? PASS_FIRST_A : PASS_FIRST_B;
            passage_since = now;
        }
        return;
    }
    bool a_first = passage_state == PASS_FIRST_A || passage_state == PASS_A_TO_B;
    bool first = a_first ? a : b, second = a_first ? b : a;
    if (passage_first_released && first) { passage_rearm(); return; }
    if (!first) passage_first_released = true;
    if (passage_state == PASS_FIRST_A || passage_state == PASS_FIRST_B) {
        if (now - passage_since > 3000U) passage_rearm();
        else if (second) {
            passage_state = a_first ? PASS_A_TO_B : PASS_B_TO_A;
            passage_since = now;
            passage_clear_samples = 0;
        }
        return;
    }
    if (now - passage_since > 5000U || (first && !second)) { passage_rearm(); return; }
    if (!clear) { passage_clear_samples = 0; return; }
    if (++passage_clear_samples >= 2U) {
        int32_t *counter = a_first ? &entries : &exits;
        if (*counter < INT32_MAX) ++*counter;
        passage_rearm();
    }
}

static void set_zone_threshold(Zone *zone, int threshold) {
    zone->threshold = threshold;
    zone->near = zone->valid && zone->distance <= threshold;
    zone->pending = 0;
    zone->digits = 0;
    zone->invalid_entry = false;
    passage_rearm();
    profile = PROFILE_CUSTOM;
}

static const struct { int a, b; bool armed_a, armed_b, counting, climate; } profiles[] = {
    {25,25,true,true,false,false}, {25,25,true,true,false,false},
    {40,40,true,true,false,false}, {40,25,true,false,false,false},
    {60,60,false,false,true,false}, {20,20,false,false,false,false},
    {25,25,false,false,false,true}, {25,25,false,false,false,false}
};

static void apply_profile(int selection) {
    set_zone_threshold(&zones[0], profiles[selection].a);
    set_zone_threshold(&zones[1], profiles[selection].b);
    zones[0].armed = profiles[selection].armed_a;
    zones[1].armed = profiles[selection].armed_b;
    count_mode = profiles[selection].counting;
    climate_armed = profiles[selection].climate;
    passage_rearm();
    profile = selection;
}

static void update_climate_alarm(void) {
    if (!climate_valid || !climate_armed) temperature_alarm = humidity_alarm = false;
    else {
        temperature_alarm = temperature >= temperature_limit - (temperature_alarm ? 2 : 0);
        humidity_alarm = humidity >= humidity_limit - (humidity_alarm ? 3 : 0);
    }
    climate_alarm = temperature_alarm || humidity_alarm;
}

static void update_climate_stats(void) {
    if (!climate_valid) return;
    if (temp_min < 0 || temperature < temp_min) temp_min = temperature;
    if (temperature > temp_max) temp_max = temperature;
    if (hum_min < 0 || humidity < hum_min) hum_min = humidity;
    if (humidity > hum_max) hum_max = humidity;
}

static bool read_dht(void) {
    uint8_t data[5] = {0};
    bool ok = false;
    write_pin(dht, false);
    configure_pin(dht, GPIO_MODE_OUTPUT_OD, GPIO_NOPULL);
    HAL_Delay(20);
    uint32_t irq = __get_PRIMASK();
    __disable_irq();
    write_pin(dht, true);
    configure_pin(dht, GPIO_MODE_INPUT, GPIO_PULLUP);
    if (!wait_level(dht, true, 30) || !wait_level(dht, false, 120) || !wait_level(dht, true, 120) || !wait_level(dht, false, 120)) goto done;
    for (unsigned bit = 0; bit < 40; bit++) {
        if (!wait_level(dht, true, 100)) goto done;
        uint32_t start = DWT->CYCCNT;
        if (!wait_level(dht, false, 100)) goto done;
        uint32_t high_us = (uint32_t)(DWT->CYCCNT - start) / cycles_per_us;
        data[bit / 8] = (uint8_t)((data[bit / 8] << 1) | (high_us > 45));
    }
    if ((uint8_t)(data[0] + data[1] + data[2] + data[3]) == data[4] && data[0] <= 100 && data[2] <= 60) {
        humidity = data[0];
        temperature = data[2];
        ok = true;
    }
done:
    __set_PRIMASK(irq);
    return ok;
}

/* The two keypads share columns. Only one open-drain row is low at a time. */
static int scan_keys(void) {
    int found = 0;
    for (unsigned row = 0; row < 8; row++) {
        write_pin(rows[row], false);
        wait_us(12);
        for (unsigned col = 0; col < 4; col++) {
            if (read_pin(cols[col])) continue;
            if (found != 0) found = -1;
            else found = (int)(row * 4 + col + 1);
        }
        write_pin(rows[row], true);
    }
    return found;
}
static enum StimmyScreen screen_mode = MODE_CPU;
static bool group_info_active;
static unsigned group_page;
#define KEY_HOLD_MS 900U
#define INTRO_DURATION_MS 6500U
static bool intro_active;
static uint32_t intro_started;
static unsigned rps_player, rps_cpu;
static unsigned rps_wins, rps_draws, rps_losses;
static char ttt_board[9];
static const uint8_t ttt_lines[8][3] = {
    {0,1,2},{3,4,5},{6,7,8},{0,3,6},{1,4,7},{2,5,8},{0,4,8},{2,4,6}
};

static void reset_game(void) {
    rps_player = rps_cpu = 0;
    memset(ttt_board, 0, sizeof(ttt_board));
}

static void replay_intro(void) {
    intro_started = HAL_GetTick();
    intro_active = true;
}

static void select_screen(enum StimmyScreen mode) {
    if (screen_mode != mode) reset_game();
    screen_mode = mode;
    group_info_active = false;
    intro_active = false;
}

static char ttt_winner(void) {
    for (unsigned i = 0; i < 8; i++) {
        char mark = ttt_board[ttt_lines[i][0]];
        if (mark && mark == ttt_board[ttt_lines[i][1]] && mark == ttt_board[ttt_lines[i][2]]) return mark;
    }
    for (unsigned i = 0; i < 9; i++) if (!ttt_board[i]) return 0;
    return 'D';
}

static int ttt_find_move(char mark) {
    for (unsigned i = 0; i < 9; i++) {
        if (ttt_board[i]) continue;
        ttt_board[i] = mark;
        char winner = ttt_winner();
        ttt_board[i] = 0;
        if (winner == mark) return (int)i;
    }
    return -1;
}

static void ttt_cpu_move(void) {
    if (ttt_winner()) return;
    int move = ttt_find_move('O');
    if (move < 0) move = ttt_find_move('X');
    if (move < 0 && !ttt_board[4]) move = 4;
    if (move < 0) {
        unsigned start = (DWT->CYCCNT ^ HAL_GetTick()) % 9U;
        for (unsigned i = 0; i < 9; i++) {
            unsigned position = (start + i) % 9U;
            if (!ttt_board[position]) { move = (int)position; break; }
        }
    }
    if (move >= 0) ttt_board[move] = 'O';
}

static bool handle_mode_key(char key) {
    if (key == 'C') {
        select_screen((enum StimmyScreen)((screen_mode + 1U) % MODE_COUNT));
        return true;
    }
    if (key == 'D') { select_screen(MODE_CPU); return true; }
    if (screen_mode == MODE_PROFILES && key >= '1' && key <= '7') {
        apply_profile(key - '0');
        return true;
    }
    if (screen_mode <= MODE_ACTIVITY || key == 'A' || key == 'B') return false;
    if (key == '#') { reset_game(); return true; }
    if (screen_mode == MODE_RPS && key >= '1' && key <= '3') {
        rps_player = (unsigned)(key - '0');
        rps_cpu = 1U + ((DWT->CYCCNT ^ HAL_GetTick()) % 3U);
        if (rps_player == rps_cpu) rps_draws++;
        else if ((rps_player + 3U - rps_cpu) % 3U == 1U) rps_wins++;
        else rps_losses++;
    } else if (screen_mode == MODE_TTT && key >= '1' && key <= '9' && !ttt_winner()) {
        unsigned position = (unsigned)(key - '1');
        if (!ttt_board[position]) {
            ttt_board[position] = 'X';
            ttt_cpu_move();
        }
    }
    return true;
}

static char key_at(int index) {
    unsigned row = (unsigned)(index - 1) / 4;
    return keys[row % 4][(index - 1) % 4];
}

/* Both physical and browser keypads use this handler. */
static void handle_key(unsigned zone_index, char key, bool held) {
    Zone *zone = &zones[zone_index];
    if (key == 'B' && held) {
        if (test_status == TEST_RUNNING) test_status = TEST_STOPPED;
        else start_self_test();
        return;
    }
    if (test_status == TEST_RUNNING) return;
    if (key == 'C' && held) { select_screen(MODE_PROFILES); return; }
    if ((key == '#' && held) || (key == '*' && !zone->digits) ||
        (key == '#' && !group_info_active && screen_mode <= MODE_ACTIVITY && !zone->digits)) {
        replay_intro();
        return;
    }
    intro_active = false;
    if (key == 'A' && !held) {
        group_info_active = !group_info_active;
        if (group_info_active) group_page = 0;
        return;
    }
    if (group_info_active) {
        if (key == 'C' || key == '#') group_page ^= 1U;
        if (key == 'D') {
            select_screen(MODE_CPU);
        }
        return;
    }
    if (key == '*' && zone->digits) {
        zone->pending = 0;
        zone->digits = 0;
        zone->invalid_entry = false;
        return;
    }
    if (handle_mode_key(key)) return;
    zone->invalid_entry = false;
    if (key >= '0' && key <= '9') {
        if (zone->digits == 3) { zone->digits = 0; zone->pending = 0; }
        zone->pending = zone->pending * 10 + key - '0';
        zone->digits++;
    } else if (key == '#') {
        if (zone->digits && zone->pending >= 5 && zone->pending <= 200) {
            set_zone_threshold(zone, zone->pending);
        } else zone->invalid_entry = true;
        zone->pending = 0;
        zone->digits = 0;
    } else if (key == 'A') {
        zone->armed = !zone->armed;
        profile = PROFILE_CUSTOM;
    } else if (key == 'B') {
        set_zone_threshold(zone, 25);
    }
}

static void handle_physical_key(int index, bool held) {
    unsigned zone = (unsigned)(index - 1) / 16U;
    handle_key(zone, key_at(index), held);
    check_test(zone == 0 ? CHECK_KEYPAD_A : CHECK_KEYPAD_B);
}

static void keypad_service(void) {
    static int candidate, stable;
    static uint32_t changed;
    static int pending_hold;
    static uint32_t pressed_at;
    static bool blocked;
    int current = scan_keys();
    uint32_t now = HAL_GetTick();
    if (current < 0) {
        blocked = true;
        pending_hold = 0;
    }
    if (current != candidate) { candidate = current; changed = now; }
    if (candidate == 0 && now - changed >= 30) blocked = false;
    if (candidate != stable && now - changed >= 30) {
        stable = candidate;
        if (stable == 0) {
            if (pending_hold && !blocked) handle_physical_key(pending_hold, false);
            pending_hold = 0;
            blocked = false;
        } else {
            pending_hold = 0;
            if (stable > 0 && !blocked) {
                if (strchr("ABC#", key_at(stable))) {
                    pending_hold = stable;
                    pressed_at = now;
                } else handle_physical_key(stable, false);
            }
        }
    }
    if (pending_hold && current == pending_hold && now - pressed_at >= KEY_HOLD_MS) {
        handle_physical_key(pending_hold, true);
        pending_hold = 0;
    }
}

/* Compact 5x7 font, one glyph column per byte. */
static const uint8_t font_digits[10][5] = {
    {0x3e,0x51,0x49,0x45,0x3e},{0,0x42,0x7f,0x40,0},{0x42,0x61,0x51,0x49,0x46},
    {0x21,0x41,0x45,0x4b,0x31},{0x18,0x14,0x12,0x7f,0x10},{0x27,0x45,0x45,0x45,0x39},
    {0x3c,0x4a,0x49,0x49,0x30},{1,0x71,9,5,3},{0x36,0x49,0x49,0x49,0x36},{6,0x49,0x49,0x29,0x1e}
};
static const uint8_t font_letters[26][5] = {
    {0x7e,0x11,0x11,0x11,0x7e},{0x7f,0x49,0x49,0x49,0x36},{0x3e,0x41,0x41,0x41,0x22},
    {0x7f,0x41,0x41,0x22,0x1c},{0x7f,0x49,0x49,0x49,0x41},{0x7f,9,9,9,1},
    {0x3e,0x41,0x49,0x49,0x7a},{0x7f,8,8,8,0x7f},{0,0x41,0x7f,0x41,0},
    {0x20,0x40,0x41,0x3f,1},{0x7f,8,0x14,0x22,0x41},{0x7f,0x40,0x40,0x40,0x40},
    {0x7f,2,0x0c,2,0x7f},{0x7f,4,8,0x10,0x7f},{0x3e,0x41,0x41,0x41,0x3e},
    {0x7f,9,9,9,6},{0x3e,0x41,0x51,0x21,0x5e},{0x7f,9,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{1,1,0x7f,1,1},{0x3f,0x40,0x40,0x40,0x3f},
    {0x1f,0x20,0x40,0x20,0x1f},{0x3f,0x40,0x38,0x40,0x3f},{0x63,0x14,8,0x14,0x63},
    {7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43}
};
static void glyph(char c, uint8_t *out) {
    memset(out, 0, 5);
    if (c >= '0' && c <= '9') memcpy(out, font_digits[c - '0'], 5);
    else if (c >= 'A' && c <= 'Z') memcpy(out, font_letters[c - 'A'], 5);
    else if (c == '-') memset(out, 8, 5);
    else if (c == ':') out[2] = 0x36;
    else if (c == '!') out[2] = 0x5f;
    else if (c == '\'') out[2] = 0x03;
    else if (c == ',') { out[2] = 0x40; out[3] = 0x20; }
    else if (c == '%') { uint8_t p[5] = {0x63,0x13,8,0x64,0x63}; memcpy(out,p,5); }
    else if (c == '#') { uint8_t p[5] = {0x14,0x7f,0x14,0x7f,0x14}; memcpy(out,p,5); }
    else if (c == '*') { uint8_t p[5] = {8,0x2a,0x1c,0x2a,8}; memcpy(out,p,5); }
    else if (c == '/') { uint8_t p[5] = {0x20,0x10,8,4,2}; memcpy(out,p,5); }
}

typedef struct {
    I2C_HandleTypeDef *bus;
    uint16_t address;
    uint8_t buffer[8][128];
    unsigned page;
    uint32_t last_attempt, next_frame;
    bool ready, software_i2c;
} Display;
static Display displays[2] = {{.bus=&bus1}, {.bus=&bus2}};

static Pin display_clock(const Display *display) {
    return (Pin){GPIOB, display->bus == &bus1 ? GPIO_PIN_6 : GPIO_PIN_10};
}
static Pin display_data(const Display *display) {
    return (Pin){GPIOB, display->bus == &bus1 ? GPIO_PIN_7 : GPIO_PIN_11};
}

/* The STM32F1 I2C peripheral can fail to produce START after bus faults.
 * Fall back to open-drain GPIO I2C on the very same two pins. */
static void enable_software_i2c(Display *display) {
    Pin clock = display_clock(display), data = display_data(display);
    __HAL_I2C_DISABLE(display->bus);
    write_pin(clock, true);
    write_pin(data, true);
    configure_pin(clock, GPIO_MODE_OUTPUT_OD, GPIO_NOPULL);
    configure_pin(data, GPIO_MODE_OUTPUT_OD, GPIO_NOPULL);
    display->software_i2c = true;
}

static bool software_clock_high(Pin clock) {
    write_pin(clock, true);
    if (!wait_level(clock, true, 1000)) return false;
    wait_us(OLED_HALF_PERIOD_US);
    return true;
}

static bool software_write_byte(Pin clock, Pin data, uint8_t value) {
    for (uint8_t mask = 0x80; mask; mask >>= 1) {
        write_pin(data, (value & mask) != 0);
        wait_us(OLED_HALF_PERIOD_US);
        if (!software_clock_high(clock)) return false;
        write_pin(clock, false);
    }
    write_pin(data, true);
    wait_us(OLED_HALF_PERIOD_US);
    if (!software_clock_high(clock)) return false;
    bool acknowledged = !read_pin(data);
    write_pin(clock, false);
    return acknowledged;
}

static void software_stop(Pin clock, Pin data) {
    write_pin(clock, false);
    write_pin(data, false);
    wait_us(OLED_HALF_PERIOD_US);
    software_clock_high(clock);
    write_pin(data, true);
    wait_us(OLED_HALF_PERIOD_US);
}

static bool software_transfer(Display *display, const uint8_t *bytes, unsigned size) {
    Pin clock = display_clock(display), data = display_data(display);
    write_pin(data, true);
    if (!software_clock_high(clock)) return false;
    if (!read_pin(data)) return false;

    write_pin(data, false);
    wait_us(OLED_HALF_PERIOD_US);
    write_pin(clock, false);
    bool ok = software_write_byte(clock, data, (uint8_t)display->address);
    for (unsigned i = 0; ok && i < size; i++) {
        ok = software_write_byte(clock, data, bytes[i]);
    }
    software_stop(clock, data);
    return ok;
}

static bool display_transfer(Display *display, uint8_t *bytes, uint16_t size) {
    if (display->software_i2c) return software_transfer(display, bytes, size);
    return HAL_I2C_Master_Transmit(display->bus, display->address, bytes, size, 80) == HAL_OK;
}

static bool oled_command(Display *display, const uint8_t *commands, uint16_t size) {
    uint8_t data[32] = {0};
    if (size > sizeof(data) - 1) return false;
    memcpy(data + 1, commands, size);
    return display_transfer(display, data, size + 1);
}
static bool oled_init(Display *display) {
    /* Probe both common SSD1306 addresses independently on each bus. */
    const uint8_t init[] = {0xae,0xd5,0x80,0xa8,0x3f,0xd3,0,0x40,0x8d,0x14,0x20,0x02,0xa1,0xc8,0xda,0x12,0x81,0x7f,0xd9,0xf1,0xdb,0x40,0xa4,0xa6,0xaf};
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        for (uint16_t address = 0x3c; address <= 0x3d; address++) {
            display->address = address << 1;
            bool found = display->software_i2c
                ? software_transfer(display, NULL, 0)
                : HAL_I2C_IsDeviceReady(display->bus, display->address, 1, 15) == HAL_OK;
            if (found && oled_command(display, init, sizeof(init))) return true;
        }
        if (display->software_i2c) break;
        enable_software_i2c(display);
    }
    return false;
}
static void text_line(Display *display, unsigned page, const char *text) {
    for (unsigned index = 0; text[index] && index < 21; index++) glyph(text[index], &display->buffer[page][index * 6]);
}
static bool zone_alert(const Zone *zone) { return zone->armed && zone->valid && zone->near; }

static int32_t iot_ack_id, iot_ack_status;
static int32_t alert_sequence;
static unsigned alert_causes, previous_alert_mask;

static void record_alarm_edges(void) {
    unsigned mask = (zone_alert(&zones[0]) ? ALERT_ZONE_A : 0U) |
                    (zone_alert(&zones[1]) ? ALERT_ZONE_B : 0U) |
                    (temperature_alarm ? ALERT_TEMP : 0U) |
                    (humidity_alarm ? ALERT_HUM : 0U);
    unsigned rising = mask & ~previous_alert_mask;
    if (rising) {
        alert_sequence = alert_sequence == INT32_MAX ? 1 : alert_sequence + 1;
        alert_causes = rising;
    }
    previous_alert_mask = mask;
}

static bool apply_iot_command(char *line) {
    int32_t command[C_TOTAL];
    if (!stimmy_decode(line, 'C', command, C_TOTAL) || command[C_ID] <= 0) return false;
    if (command[C_ID] == iot_ack_id) return true;
    iot_ack_id = command[C_ID];
    iot_ack_status = 0;
    int32_t kind = command[C_KIND], index = command[C_ZONE], value = command[C_VALUE];
    if (index == 0 || index == 1) {
        Zone *zone = &zones[index];
        if (kind == CMD_THRESHOLD && value >= 5 && value <= 200) {
            set_zone_threshold(zone, value);
            iot_ack_status = 1;
        } else if (kind == CMD_ARMED && (value == 0 || value == 1)) {
            zone->armed = value != 0;
            profile = PROFILE_CUSTOM;
            iot_ack_status = 1;
        } else if (kind == CMD_KEYPAD && stimmy_valid_key(value)) {
            handle_key((unsigned)index, (char)(value & 0xff), (value & STIMMY_KEY_HELD) != 0);
            iot_ack_status = 1;
        }
    } else if (index == -1) {
        if (kind == CMD_SELF_TEST && (value == 0 || value == 1)) {
            if (value == 1 && test_status != TEST_RUNNING) start_self_test();
            else if (value == 0 && test_status == TEST_RUNNING) test_status = TEST_STOPPED;
            iot_ack_status = 1;
        } else if (kind == CMD_TEST_PROBE && value == test_id && test_status == TEST_RUNNING) {
            iot_ack_status = 1;
        } else if (kind == CMD_SCREEN && value >= MODE_CPU && value < MODE_COUNT) {
            select_screen((enum StimmyScreen)value);
            iot_ack_status = 1;
        } else if (kind == CMD_COUNT_MODE && (value == 0 || value == 1)) {
            count_mode = value != 0;
            passage_rearm();
            profile = PROFILE_CUSTOM;
            iot_ack_status = 1;
        } else if (kind == CMD_RESET_COUNTS && value == 0) {
            entries = exits = 0;
            passage_rearm();
            iot_ack_status = 1;
        } else if (kind == CMD_PROFILE && value > PROFILE_CUSTOM && value < PROFILE_TOTAL) {
            apply_profile(value);
            iot_ack_status = 1;
        } else if (kind == CMD_CLIMATE_ARMED && (value == 0 || value == 1)) {
            climate_armed = value != 0;
            profile = PROFILE_CUSTOM;
            iot_ack_status = 1;
        } else if (kind == CMD_TEMP_LIMIT && value >= 10 && value <= 60) {
            temperature_limit = value;
            temperature_alarm = false;
            if (!climate_armed) { climate_armed = true; profile = PROFILE_CUSTOM; }
            iot_ack_status = 1;
        } else if (kind == CMD_HUM_LIMIT && value >= 20 && value <= 100) {
            humidity_limit = value;
            humidity_alarm = false;
            if (!climate_armed) { climate_armed = true; profile = PROFILE_CUSTOM; }
            iot_ack_status = 1;
        } else if (kind == CMD_RESET_STATS && value == 0) {
            for (unsigned i = 0; i < 2; ++i) {
                zones[i].hits = 0; zones[i].minimum = 0; zones[i].near_ms = 0;
            }
            temp_min = temp_max = hum_min = hum_max = -1;
            iot_ack_status = 1;
        }
    }
    if (iot_ack_status) check_test(CHECK_UART_RX);
    update_climate_alarm();
    return true;
}

static void iot_service(uint32_t now) {
    static size_t read_position, line_length;
    static char line[STIMMY_LINE_SIZE], output[STIMMY_LINE_SIZE];
    static uint32_t last_telemetry, last_legacy;
    static int32_t sequence;
    if (!iot_ready) return;
    size_t write_position = (sizeof(iot_rx_buffer) - __HAL_DMA_GET_COUNTER(&iot_rx_dma)) % sizeof(iot_rx_buffer);
    bool response_needed = false;
    while (read_position != write_position) {
        char byte = (char)iot_rx_buffer[read_position];
        read_position = (read_position + 1U) % sizeof(iot_rx_buffer);
        if (byte == '@') {
            line[0] = byte;
            line_length = 1;
        } else if (byte == '\n' && line_length) {
            line[line_length] = '\0';
            if (apply_iot_command(line)) response_needed = true;
            line_length = 0;
        } else if (byte != '\r' && line_length) {
            if (line_length < sizeof(line) - 1U) line[line_length++] = byte;
            else line_length = 0;
        }
    }
    record_alarm_edges();
    if (!response_needed && now - last_telemetry < 250U) return;
    last_telemetry = now;
    sequence = sequence == INT32_MAX ? 1 : sequence + 1;
    int32_t values[F_TOTAL] = {0};
    values[F_SEQ] = sequence;
    values[F_UPTIME] = now / 1000U;
    values[F_CLIMATE] = climate_valid;
    values[F_TEMP] = temperature;
    values[F_HUM] = humidity;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned base = i == 0 ? F_A_VALID : F_B_VALID;
        const Zone *zone = &zones[i];
        values[base] = zone->valid;
        values[base + 1U] = zone->distance;
        values[base + 2U] = zone->threshold;
        values[base + 3U] = zone->armed;
        values[base + 4U] = zone->near;
        values[base + 5U] = zone->motion_valid;
        values[base + 6U] = zone->speed;
    }
    values[F_ALARM] = zone_alert(&zones[0]) || zone_alert(&zones[1]) || climate_alarm;
    values[F_COUNT_MODE] = count_mode;
    values[F_ENTRIES] = entries;
    values[F_EXITS] = exits;
    values[F_ACK_ID] = iot_ack_id;
    values[F_ACK_STATUS] = iot_ack_status;
    values[F_PROFILE] = profile;
    values[F_CLIMATE_ARMED] = climate_armed;
    values[F_TEMP_LIMIT] = temperature_limit;
    values[F_HUM_LIMIT] = humidity_limit;
    values[F_CLIMATE_ALARM] = climate_alarm;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned base = i == 0 ? F_A_HITS : F_B_HITS;
        values[base] = zones[i].hits;
        values[base + 1] = zones[i].minimum;
        values[base + 2] = zones[i].near_ms / 1000U;
    }
    values[F_TEMP_MIN] = temp_min; values[F_TEMP_MAX] = temp_max;
    values[F_HUM_MIN] = hum_min; values[F_HUM_MAX] = hum_max;
    values[F_TEMP_ALARM] = temperature_alarm; values[F_HUM_ALARM] = humidity_alarm;
    values[F_ALERT_SEQUENCE] = alert_sequence; values[F_ALERT_CAUSES] = alert_causes;
    values[F_TEST_ID] = test_id; values[F_TEST_SECONDS] = test_seconds(HAL_GetTick());
    values[F_TEST_STATUS] = test_status; values[F_TEST_CHECKS] = test_checks;
    size_t length = stimmy_encode(output, sizeof(output), 'T', values, F_TOTAL);
    if (length) HAL_UART_Transmit(&iot_uart, (uint8_t *)output, (uint16_t)length, 30U);
    /* Keep the previous dashboard receiving its original telemetry while its
     * ESP32 firmware is waiting for the separate USB upload. */
    if (response_needed || now - last_legacy >= 500U) {
        last_legacy = now;
        length = stimmy_encode(output, sizeof(output), 'T', values, F_TEMP_ALARM);
        if (length) HAL_UART_Transmit(&iot_uart, (uint8_t *)output, (uint16_t)length, 30U);
        values[F_ALARM] = zone_alert(&zones[0]) || zone_alert(&zones[1]);
        length = stimmy_encode(output, sizeof(output), 'T', values, F_PROFILE);
        if (length) HAL_UART_Transmit(&iot_uart, (uint8_t *)output, (uint16_t)length, 30U);
    }
}

static void pixel(Display *display, int x, int y) {
    if (x >= 0 && x < 128 && y >= 0 && y < 64) display->buffer[y / 8][x] |= 1U << (y % 8);
}

static void draw_text(Display *display, int x, int y, const char *text, int scale) {
    for (; *text; text++, x += 6 * scale) {
        uint8_t columns[5];
        glyph(*text, columns);
        for (int col = 0; col < 5; col++) {
            for (int row = 0; row < 7; row++) {
                if (!(columns[col] & (1U << row))) continue;
                for (int dx = 0; dx < scale; dx++) {
                    for (int dy = 0; dy < scale; dy++)
                        pixel(display, x + col * scale + dx, y + row * scale + dy);
                }
            }
        }
    }
}

static void centered_text(Display *display, int center, int y, const char *text, int scale) {
    int width = ((int)strlen(text) * 6 - 1) * scale;
    draw_text(display, center - width / 2, y, text, scale);
}

static void render_measurements(Display *display, unsigned page) {
    char text[32];
    if (page == 1U) {
        centered_text(display, 64, 0, "DISTANCE / MOTION", 1);
        for (unsigned i = 0; i < 2; ++i) {
            int y = 12 + (int)i * 21;
            if (zones[i].valid) snprintf(text,sizeof(text),"%c: %d CM",'A'+i,zones[i].distance);
            else snprintf(text,sizeof(text),"%c: NO ECHO",'A'+i);
            centered_text(display,64,y,text,1);
            if (zones[i].motion_valid) snprintf(text,sizeof(text),"%s %dCM/S",zones[i].speed < -15 ? "NEARER" : zones[i].speed > 15 ? "AWAY" : "STEADY",zones[i].speed < 0 ? -zones[i].speed : zones[i].speed);
            else snprintf(text,sizeof(text),"MOTION --");
            centered_text(display,64,y+9,text,1);
        }
        centered_text(display,64,56,"C NEXT    D CPU",1);
        return;
    }
    if (page == 2U) {
        static const char *const mode_names[] = {"CUSTOM","SECURITY","PARKING","DESK","DOORWAY","STORAGE","CLIMATE","RANGE"};
        snprintf(text,sizeof(text),"MODE: %s",mode_names[profile]);
        centered_text(display,64,0,text,1);
        if (count_mode) {
            snprintf(text,sizeof(text),"IN %ld OUT %ld",(long)entries,(long)exits);
            centered_text(display,64,14,text,1);
            snprintf(text,sizeof(text),"INSIDE %ld",(long)(entries > exits ? entries-exits : 0));
            centered_text(display,64,26,text,1);
        } else {
            snprintf(text,sizeof(text),"A EVENTS %ld",(long)zones[0].hits); centered_text(display,64,13,text,1);
            snprintf(text,sizeof(text),"B EVENTS %ld",(long)zones[1].hits); centered_text(display,64,23,text,1);
        }
        snprintf(text,sizeof(text),"NEAR A%luS B%luS",(unsigned long)(zones[0].near_ms/1000U),(unsigned long)(zones[1].near_ms/1000U));
        centered_text(display,64,38,text,1);
        centered_text(display,64,56,"C NEXT    D CPU",1);
        return;
    }
    centered_text(display, 64, 0, "ENVIRONMENT", 1);
    if (climate_valid) {
        snprintf(text, sizeof(text), "%dC", temperature);
        centered_text(display, 32, 13, text, 2);
        snprintf(text, sizeof(text), "%d%%", humidity);
        centered_text(display, 96, 13, text, 2);
    } else {
        centered_text(display, 32, 13, "--", 2);
        centered_text(display, 96, 13, "--", 2);
    }
    centered_text(display, 32, 29, "TEMP", 1);
    centered_text(display, 96, 29, "HUMIDITY", 1);
    for (int x = 8; x < 120; x++) pixel(display, x, 38);
    for (unsigned i = 0; i < 2; i++) {
        if (zones[i].valid) snprintf(text, sizeof(text), "%c: %dCM", 'A' + i, zones[i].distance);
        else snprintf(text, sizeof(text), "%c: NO ECHO", 'A' + i);
        centered_text(display, 32 + (int)i * 64, 42, text, 1);
    }
    centered_text(display, 64, 56, temperature_alarm && humidity_alarm ? "TEMP + HUM ALERT" :
                  temperature_alarm ? "TEMP ALERT" : humidity_alarm ? "HUMIDITY ALERT" :
                  climate_armed ? "CLIMATE ARMED" : "A GROUP", 1);
}

static void render_profiles(Display *display) {
    static const char *const names[] = {"CUSTOM", "SECURITY", "PARKING", "DESK", "DOORWAY", "STORAGE", "CLIMATE", "RANGE"};
    char text[24];
    centered_text(display, 64, 0, "MONITORING MODE", 1);
    centered_text(display, 64, 10, names[profile], 2);
    snprintf(text, sizeof(text), "A:%d %s B:%d %s", zones[0].threshold, zones[0].armed ? "ON" : "OFF",
             zones[1].threshold, zones[1].armed ? "ON" : "OFF");
    centered_text(display, 64, 28, text, 1);
    snprintf(text, sizeof(text), "CLIMATE:%s COUNT:%s", climate_armed ? "ON" : "OFF", count_mode ? "ON" : "OFF");
    centered_text(display, 64, 38, text, 1);
    centered_text(display, 64, 48, "1-7 SELECT PROFILE", 1);
    centered_text(display, 64, 56, "C NEXT     D CPU", 1);
}

static const char *test_result(unsigned check) { return test_checks & check ? "OK" : "--"; }

static void render_self_test(Display *display, unsigned seconds) {
    static const char *const phases[] = {"TEST: ZONE A", "TEST: ZONE B", "TEST: TEMPERATURE", "TEST: HUMIDITY"};
    char text[24];
    snprintf(text, sizeof(text), "SYSTEM TEST %uS", seconds);
    centered_text(display, 64, 0, text, 1);
    centered_text(display, 64, 9, phases[(STIMMY_TEST_SECONDS - seconds) / 5U], 1);
    snprintf(text, sizeof(text), "SONAR A:%s B:%s", test_result(CHECK_SONAR_A), test_result(CHECK_SONAR_B));
    centered_text(display, 64, 19, text, 1);
    snprintf(text, sizeof(text), "DHT:%s UART:%s", test_result(CHECK_DHT), test_result(CHECK_UART_RX));
    centered_text(display, 64, 28, text, 1);
    snprintf(text, sizeof(text), "OLED A:%s B:%s", test_result(CHECK_OLED_A), test_result(CHECK_OLED_B));
    centered_text(display, 64, 37, text, 1);
    snprintf(text, sizeof(text), "KEY A:%s B:%s", test_result(CHECK_KEYPAD_A), test_result(CHECK_KEYPAD_B));
    centered_text(display, 64, 46, text, 1);
    centered_text(display, 64, 56, "HOLD B TO STOP", 1);
}

static void render_summary(Display *display) {
    char text[32];
    bool alarm = zone_alert(&zones[0]) || zone_alert(&zones[1]) || climate_alarm;
    centered_text(display, 64, 0, "CPU STATUS", 1);
    snprintf(text, sizeof(text), "%lu MHZ", (unsigned long)(HAL_RCC_GetHCLKFreq() / 1000000U));
    centered_text(display, 64, 10, text, 2);
    snprintf(text, sizeof(text), "UP %luS  %s", (unsigned long)(HAL_GetTick() / 1000U), alarm ? "ALARM" : "OK");
    centered_text(display, 64, 26, text, 1);
    for (unsigned i = 0; i < 2; i++) {
        Zone *zone = &zones[i];
        const char *status = !zone->armed ? "OFF" : !zone->valid ? "NO ECHO" : zone->near ? "NEAR" : "CLEAR";
        if (zone->invalid_entry) snprintf(text, sizeof(text), "%c: USE 5-200CM", 'A' + i);
        else if (zone->digits) snprintf(text, sizeof(text), "%c: %d #SAVE", 'A' + i, zone->pending);
        else snprintf(text, sizeof(text), "%c: %dCM %s", 'A' + i, zone->threshold, status);
        draw_text(display, 6, 37 + (int)i * 9, text, 1);
    }
    centered_text(display, 64, 56, "A GROUP    C MODES", 1);
}

typedef struct {
    const char *name;
    const char *second_line;
    const char *id;
} GroupMember;

static const GroupMember group_members[] = {
    {"MAAHIER A HAAI", NULL, "1831883642"},
    {"AB DULLAH AL MARUF", NULL, "2212472042"},
    {"SAMIYEEL ALIM BINAAF", NULL, "2212779042"},
    {"SYED MOHAMMAD ZUBAER", "ABDULLAH", "2323821042"},
};

static void render_group(Display *display, unsigned page) {
    centered_text(display, 64, 0, page == 0 ? "GROUP 1   1/2" : "GROUP 1   2/2", 1);
    for (int x = 8; x < 120; x++) pixel(display, x, 9);
    for (unsigned i = 0; i < 2; i++) {
        const GroupMember *member = &group_members[page * 2U + i];
        int y = 12 + (int)i * 20;
        centered_text(display, 64, y, member->name, 1);
        if (member->second_line) {
            y += 8;
            centered_text(display, 64, y, member->second_line, 1);
        }
        centered_text(display, 64, y + 8, member->id, 1);
    }
    centered_text(display, 64, 57, "C NEXT    A BACK", 1);
}

static void choice_icon(Display *display, int center, int y, unsigned choice) {
    /* Three 12 x 12 pixel-art sprites: rock, paper and scissors. */
    static const uint16_t icons[3][12] = {
        {0x000,0x078,0x0fc,0x1fe,0x3fe,0x7ff,0x7df,0x7ff,0x3ff,0x1fe,0x0fc,0x000},
        {0x1fc,0x306,0x506,0x7fe,0x402,0x5fa,0x402,0x5fa,0x402,0x4f2,0x7fe,0x000},
        {0x801,0x403,0x206,0x10c,0x098,0x070,0x070,0x198,0x30c,0x48a,0x30c,0x000}
    };
    for (int row = 0; row < 12; row++) {
        for (int col = 0; col < 12; col++) {
            if (!(icons[choice - 1][row] & (1U << (11 - col)))) continue;
            for (int dy = 0; dy < 2; dy++) {
                for (int dx = 0; dx < 2; dx++) pixel(display, center - 12 + col * 2 + dx, y + row * 2 + dy);
            }
        }
    }
}

static void render_rps(Display *display) {
    char score[24];
    centered_text(display, 64, 1, "ROCK PAPER SCISSORS", 1);
    if (!rps_player) {
        static const char *labels[] = {"1 ROCK", "2 PAPER", "3 SCIS"};
        for (unsigned i = 0; i < 3; i++) {
            int center = 20 + (int)i * 43;
            choice_icon(display, center, 13, i + 1);
            centered_text(display, center, 39, labels[i], 1);
        }
        centered_text(display, 64, 56, "C NEXT   D EXIT", 1);
        return;
    }
    centered_text(display, 26, 12, "YOU", 1);
    centered_text(display, 102, 12, "STIMMY", 1);
    choice_icon(display, 26, 21, rps_player);
    choice_icon(display, 102, 21, rps_cpu);
    centered_text(display, 64, 28, "VS", 1);
    const char *result = rps_player == rps_cpu ? "DRAW!" : (rps_player + 3U - rps_cpu) % 3U == 1U ? "YOU WIN!" : "STIMMY WINS!";
    centered_text(display, 64, 45, result, 1);
    snprintf(score, sizeof(score), "%uW %uD %uL", rps_wins % 1000U, rps_draws % 1000U, rps_losses % 1000U);
    draw_text(display, 2, 56, score, 1);
    draw_text(display, 89, 56, "1-3 #", 1);
}

static void render_ttt(Display *display) {
    centered_text(display, 64, 1, "TIC TAC TOE", 1);
    const int left = 3, top = 12, cell = 17;
    for (int i = 1; i < 3; i++) {
        for (int offset = 0; offset < 50; offset++) {
            pixel(display, left + cell * i, top + offset);
            pixel(display, left + offset, top + cell * i);
        }
    }
    for (unsigned position = 0; position < 9; position++) {
        int center = left + (int)(position % 3) * cell + 8;
        int y = top + (int)(position / 3) * cell;
        char mark[] = {ttt_board[position] ? ttt_board[position] : (char)('1' + position), 0};
        centered_text(display, center, y + (ttt_board[position] ? 2 : 5), mark, ttt_board[position] ? 2 : 1);
    }
    char result = ttt_winner();
    const char *status = result == 'X' ? "YOU WIN!" : result == 'O' ? "STIMMY WON" : result == 'D' ? "DRAW!" : "YOUR TURN";
    centered_text(display, 92, 14, status, 1);
    centered_text(display, 92, 24, result ? "# NEW GAME" : "YOU:X CPU:O", 1);
    centered_text(display, 92, 37, "1-9  #NEW", 1);
    centered_text(display, 92, 49, "C NEXT", 1);
    centered_text(display, 92, 57, "D EXIT", 1);
}

static void aquarium_fish(Display *display, int x, int y, bool left) {
    static const char *shape[] = {
        "  ####      ", " #######  # ", "## #######  ",
        "##########  ", " #######  # ", "  ####      "
    };
    for (int row = 0; row < 6; row++) {
        for (int col = 0; col < 12; col++) {
            if (shape[row][col] == '#') pixel(display, x + (left ? col : 11 - col), y + row);
        }
    }
}

static void render_aquarium(Display *display) {
    unsigned frame = HAL_GetTick() / 200U;
    /* Keep the tank open and uncluttered. */
    aquarium_fish(display, 128 - (int)((frame * 3U) % 142U), 20, true);
    aquarium_fish(display, (int)((frame * 2U + 40U) % 142U) - 12, 37, false);
    for (unsigned i = 0; i < 4; i++) {
        int x = 13 + (int)i * 25;
        int y = 54 - (int)((frame * 2U + i * 11U) % 40U);
        pixel(display, x, y - 1); pixel(display, x + 1, y); pixel(display, x, y + 1); pixel(display, x - 1, y);
    }
    for (int x = 0; x < 128; x++) pixel(display, x, 54);
    for (int plant = 18; plant < 125; plant += 31) {
        for (int y = 40; y < 54; y++) pixel(display, plant + (int)((frame + (unsigned)y) % 3U) - 1, y);
    }
    centered_text(display, 64, 57, "C NEXT   D EXIT", 1);
}

static void render_face(Display *display, int center_y, uint32_t elapsed) {
    bool blink = (elapsed >= 1000U && elapsed < 1900U) ||
                 (elapsed >= 3500U && elapsed < 4400U);
    for (int y = -23; y <= 23; y++) {
        for (int x = -23; x <= 23; x++) {
            int radius = x*x + y*y;
            if (radius >= 21*21 && radius <= 23*23) pixel(display, 64+x, center_y+y);
        }
    }
    for (int eye = -10; eye <= 10; eye += 20) {
        for (int x = -3; x <= 3; x++) {
            for (int y = -4; y <= 4; y++) {
                if (blink ? y == 0 : x*x*2 + y*y <= 20)
                    pixel(display, 64+eye+x, center_y-6+y);
            }
        }
    }
    for (int x = -11; x <= 11; x++) {
        int y = 10 - x*x/15;
        pixel(display, 64+x, center_y+y);
        pixel(display, 64+x, center_y+y+1);
    }
}

static void render(Display *display, unsigned view_index) {
    char text[32];
    memset(display->buffer, 0, sizeof(display->buffer));
    if (OLED_TEST) {
        text_line(display, 0, "OLED TEST");
        text_line(display, 2, view_index == 0 ? "I2C1 B6 B7" : "I2C2 B10 B11");
        text_line(display, 4, "I2C 40 KHZ");
        snprintf(text, sizeof(text), "FRAME: %lu", (unsigned long)(HAL_GetTick() / 2000));
        text_line(display, 6, text);
        return;
    }
    unsigned remaining = test_seconds(HAL_GetTick());
    if (remaining) { render_self_test(display, remaining); return; }
    uint32_t elapsed = HAL_GetTick() - intro_started;
    if (intro_active && elapsed >= INTRO_DURATION_MS) intro_active = false;
    if (intro_active) {
        unsigned index = display == &displays[0] ? 0U : 1U;
        if (display->ready && !displays[index ^ 1U].ready) {
            centered_text(display, 64, 1, "HI, I'M STIMMY!", 1);
            render_face(display, 36, elapsed);
        } else if (index == 0U) {
            centered_text(display, 64, 13, "HI, I'M", 2);
            centered_text(display, 64, 33, "STIMMY!", 2);
        } else {
            render_face(display, 27, elapsed);
            centered_text(display, 64, 55, "HELLO!", 1);
        }
        return;
    }
    if (group_info_active) render_group(display, view_index);
    else if (view_index == 0 || screen_mode == MODE_ENVIRONMENT) render_measurements(display, 0);
    else if (screen_mode == MODE_MOTION) render_measurements(display, 1);
    else if (screen_mode == MODE_ACTIVITY) render_measurements(display, 2);
    else if (screen_mode == MODE_AQUARIUM) render_aquarium(display);
    else if (screen_mode == MODE_RPS) render_rps(display);
    else if (screen_mode == MODE_TTT) render_ttt(display);
    else if (screen_mode == MODE_PROFILES) render_profiles(display);
    else render_summary(display);
}
static void display_service(unsigned index) {
    Display *display = &displays[index];
    uint32_t now = HAL_GetTick();
    if (!display->ready) {
        if (now - display->last_attempt < 1000) return;
        display->last_attempt = now;
        display->ready = oled_init(display);
        display->page = 0;
        display->next_frame = now;
        if (!display->ready) return;
    }
    if (display->page == 0) {
        if ((int32_t)(now - display->next_frame) < 0) return;
        unsigned zone_index = index;
        if (!OLED_TEST) {
            if (group_info_active) zone_index = displays[index ^ 1U].ready ? index ^ group_page : group_page;
            else if (!displays[index ^ 1U].ready) zone_index = 1U;
        }
        render(display, zone_index);
        display->next_frame = now + OLED_FRAME_INTERVAL;
    }
    uint8_t commands[] = {(uint8_t)(0xb0 | display->page), 0, 0x10};
    uint8_t data[129] = {0x40};
    memcpy(data + 1, display->buffer[display->page], 128);
    if (!oled_command(display, commands, sizeof(commands)) || !display_transfer(display, data, sizeof(data))) {
        display->ready = false;
        display->last_attempt = now;
        if (!display->software_i2c) enable_software_i2c(display);
        return;
    }
    display->page = (display->page + 1) % 8;
    if (display->page == 0) check_test(index == 0 ? CHECK_OLED_A : CHECK_OLED_B);
}

/* Copy each completed render before transmitting it. The ESP32 publishes
 * a frame only after it has received all eight pages, so the web mirror
 * cannot combine pixels from two different screen views. */
static void oled_mirror_service(uint32_t now) {
    static uint8_t snapshot[2][STIMMY_OLED_PAGES][STIMMY_OLED_WIDTH];
    static bool present[2];
    static unsigned index, page;
    static uint32_t last_send;
    static char line[STIMMY_LINE_SIZE];
    if (!iot_ready || now - last_send < 30U) return;
    last_send = now;
    if (page == 0 && index == 0) {
        for (unsigned i = 0; i < 2; i++) {
            Display *display = &displays[i];
            present[i] = display->ready;
            if (!display->ready) {
                unsigned view = i;
                if (group_info_active) view = displays[i ^ 1U].ready ? group_page ^ 1U : i ^ group_page;
                render(display, view);
            }
            memcpy(snapshot[i], display->buffer, sizeof(snapshot[i]));
        }
    }
    size_t length = stimmy_encode_oled(line, sizeof(line), index, page, present[index], snapshot[index][page]);
    if (length) HAL_UART_Transmit(&iot_uart, (uint8_t *)line, (uint16_t)length, 35U);
    if (++index == 2U) { index = 0; page = (page + 1U) % STIMMY_OLED_PAGES; }
}

int main(void) {
    HAL_Init();
    clock_init();
    if (OLED_TEST) {
        __HAL_RCC_GPIOB_CLK_ENABLE();
        __HAL_RCC_GPIOC_CLK_ENABLE();
        __HAL_RCC_AFIO_CLK_ENABLE();
        configure_pin(led, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL);
        i2c_init(&bus1, I2C1);
        i2c_init(&bus2, I2C2);
        for (;;) {
            write_pin(led, ((HAL_GetTick() / 1000U) & 1U) != 0U);
            display_service(0);
            display_service(1);
            HAL_Delay(2);
        }
    }
    gpio_init();
    iot_init();
    i2c_init(&bus1, I2C1);
    i2c_init(&bus2, I2C2);
    servo_init();
    write_pin(led, false);
    HAL_Delay(200);
    write_pin(led, true);
    replay_intro();
    uint32_t last_sonar = HAL_GetTick(), last_dht = HAL_GetTick(), servo_start = 0;
    unsigned next_zone = 0;
    bool previous_alarm = false, servo_moving = false;
    for (;;) {
        uint32_t now = HAL_GetTick();
        test_seconds(now);
        if (now - last_sonar >= 70) {
            last_sonar = now;
            measure_zone(&zones[next_zone]);
            if (zones[next_zone].valid) check_test(next_zone == 0 ? CHECK_SONAR_A : CHECK_SONAR_B);
            if (next_zone == 1U) passage_update(HAL_GetTick());
            next_zone ^= 1;
        }
        if (now - last_dht >= 2500) {
            last_dht = now;
            climate_valid = read_dht();
            if (climate_valid) check_test(CHECK_DHT);
            update_climate_stats();
        }
        update_climate_alarm();
        keypad_service();
        bool alarm = zone_alert(&zones[0]) || zone_alert(&zones[1]);
        bool test_pulse = test_status == TEST_RUNNING && ((HAL_GetTick() / 250U) & 1U) == 0U;
        write_pin(led, !(alarm || climate_alarm || test_pulse));
        if (alarm && !previous_alarm) {
            __HAL_TIM_SET_COMPARE(&servo_timer, TIM_CHANNEL_2, 1650);
            servo_start = HAL_GetTick();
            servo_moving = true;
        }
        if (servo_moving && (!alarm || HAL_GetTick() - servo_start >= 300)) {
            __HAL_TIM_SET_COMPARE(&servo_timer, TIM_CHANNEL_2, 1500);
            servo_moving = false;
        }
        previous_alarm = alarm;
        display_service(0);
        keypad_service();
        display_service(1);
        iot_service(HAL_GetTick());
        oled_mirror_service(HAL_GetTick());
        HAL_Delay(2);
    }
}
