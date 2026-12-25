// Board and interrupt setup adapted from the private Nultra v1.5.0 project.
#include "main.h"
#include "stm32_lpm_if.h"
#include "stm32wb0x_ll_gpio.h"
#include "hw_aes.h"
#include "hw_rng.h"
#include "hw_pka.h"
#include "remote.h"
#include "input.h"

static PKA_HandleTypeDef pka;
static IWDG_HandleTypeDef guard;
volatile Diagnostics trace __attribute__((section(".noinit")));

void SysTick_Handler(void) { HAL_IncTick(); }
void PKA_IRQHandler(void) { HAL_PKA_IRQHandler(&pka); }
void RADIO_TIMER_CPU_WKUP_IRQHandler(void) { HAL_RADIO_TIMER_CPU_WKUP_IRQHandler(); }
void RADIO_TIMER_ERROR_IRQHandler(void) { HAL_RADIO_TIMER_ERROR_IRQHandler(); }
void RADIO_TXRX_IRQHandler(void) { HAL_RADIO_TXRX_IRQHandler(); }
void RADIO_TXRX_SEQ_IRQHandler(void) { HAL_RADIO_TXRX_SEQ_IRQHandler(); }
void HardFault_Handler(void) { trace.error = 0xdead; NVIC_SystemReset(); }
void Error_Handler(void) { trace.error = 0xbad; NVIC_SystemReset(); }

static void board_init(void)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    const uint16_t coils = relay_en_Pin | relay_set_Pin | relay_reset_Pin;
    const uint16_t leds = led_r_Pin | led_g_Pin;
    HAL_GPIO_WritePin(GPIOB, coils, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOB, ee_en_Pin, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOA, leds, GPIO_PIN_RESET);
    GPIO_InitTypeDef io = {.Mode=GPIO_MODE_OUTPUT_PP, .Pin=coils | ee_en_Pin};
    HAL_GPIO_Init(GPIOB, &io);
    io.Pin = leds;
    HAL_GPIO_Init(GPIOA, &io);
    io = (GPIO_InitTypeDef){.Pin=button_Pin, .Mode=GPIO_MODE_INPUT, .Pull=GPIO_PULLUP};
    HAL_GPIO_Init(GPIOA, &io);
    // U2 nSLEEP and both relay inputs stay low. PB5 drives the gate
    // of Q1 high, cutting power to U3 and its two I2C pull-ups.
    HAL_PWREx_EnableGPIOPullDown(PWR_GPIO_B, coils);
    HAL_PWREx_EnableGPIOPullUp(PWR_GPIO_B, ee_en_Pin);
    HAL_PWREx_EnableGPIOPullDown(PWR_GPIO_A, leds);
    HAL_PWREx_EnableGPIOPullUp(PWR_GPIO_A, button_Pin);

    // Disconnect the digital input buffers on PB4 (direct AA voltage),
    // the unpowered EEPROM bus, UART, unused pins and RF control pins.
    // The shared MSP sets pulls for a Nucleo board. Override both banks.
    const uint16_t quiet_a = GPIO_PIN_1 | GPIO_PIN_10 | GPIO_PIN_11;
    const uint16_t quiet_b = GPIO_PIN_0 | GPIO_PIN_4 | GPIO_PIN_6 | GPIO_PIN_7 |
                             GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
    io = (GPIO_InitTypeDef){.Pin=quiet_a, .Mode=GPIO_MODE_ANALOG, .Pull=GPIO_NOPULL};
    HAL_GPIO_Init(GPIOA, &io);
    io.Pin = quiet_b;
    HAL_GPIO_Init(GPIOB, &io);
    // HAL_GPIO_Init skips PUPDR for analog pins. Clear reset pulls too.
    for (uint32_t pin = 1; pin <= GPIO_PIN_15; pin <<= 1) {
        if (quiet_a & pin) LL_GPIO_SetPinPull(GPIOA, pin, LL_GPIO_PULL_NO);
        if (quiet_b & pin) LL_GPIO_SetPinPull(GPIOB, pin, LL_GPIO_PULL_NO);
    }
    HAL_PWREx_DisableGPIOPullUp(PWR_GPIO_A, quiet_a);
    HAL_PWREx_DisableGPIOPullDown(PWR_GPIO_A, quiet_a);
    HAL_PWREx_DisableGPIOPullUp(PWR_GPIO_B, quiet_b);
    HAL_PWREx_DisableGPIOPullDown(PWR_GPIO_B, quiet_b);
    // Preserve SWD for programming. Match the normal debug pin biases.
    HAL_PWREx_EnableGPIOPullUp(PWR_GPIO_A, GPIO_PIN_2);
    HAL_PWREx_EnableGPIOPullDown(PWR_GPIO_A, GPIO_PIN_3);
    HAL_PWREx_EnablePullUpPullDownConfig();
}

#ifndef READ_ONLY_PROBE
static bool pressed(void)
{
    return HAL_GPIO_ReadPin(GPIOA, button_Pin) == GPIO_PIN_RESET;
}

static void wait_for_press(void)
{
    // On boot or after an action, a held button must be released first.
    // Sleep on the opposite edge even if the button gets stuck down.
    // ST's PWR_ExitOffMode waits for HSE readiness on wake.
    RCC_OscInitTypeDef osc = {.OscillatorType=RCC_OSCILLATORTYPE_HSE, .HSEState=RCC_HSE_ON};
    if (HAL_RCC_OscConfig(&osc)) Error_Handler();
    // Allow SWD to attach after battery insertion, including on a board
    // whose reset wire is missing. Never issue commands on boot.
    if (LL_RCC_IsActiveFlag_PORRST()) HAL_Delay(1200);
    // No radio, watchdog, ADC, RTC or UART needed while waiting.
    HAL_PWREx_DisableBleHostCpuWakeUp();
    HAL_PWREx_DisableBleWakeUp();
    HAL_PWREx_DisableInternalWakeUpLine();
    HAL_PWREx_DisableInternalWakeUpLineLpuart();
    bool armed = false;
    for (;;) {
        HAL_Delay(DEBOUNCE_MS);
        bool down = pressed();
        if (armed && down) break;
        if (!down) armed = true;
        HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PA9, armed ? PWR_WUP_FALLEDG : PWR_WUP_RISIEDG);
        __disable_irq();
        if (pressed() != armed) {
            HAL_SuspendTick();
            PWR_EnterOffMode();
            PWR_ExitOffMode();
            HAL_ResumeTick();
        }
        __enable_irq();
        HAL_PWR_DisableWakeUpPin(PWR_WAKEUP_PA9);
    }
}

static Action read_action(void)
{
    wait_for_press();
    Taps taps = {.down=true, .sample=true, .count=1, .changed=HAL_GetTick()};
    for (;;) {
        Action result = taps_update(&taps, pressed(), HAL_GetTick());
        if (result != WAIT) return result;
        __WFI(); // SysTick only during debounce and tap counting
    }
}

#endif

static void show_battery(void)
{
    ADC_HandleTypeDef adc = {.Instance=ADC1};
    adc.Init.ConversionType = ADC_CONVERSION_WITH_DS;
    adc.Init.SequenceLength = 1;
    adc.Init.SamplingMode = ADC_SAMPLING_AT_START;
    adc.Init.SampleRate = ADC_SAMPLE_RATE_16;
    adc.Init.InvertOutputMode = ADC_DATA_INVERT_SING;
    adc.Init.Overrun = ADC_NEW_DATA_IS_LOST;
    adc.Init.ContinuousConvMode = DISABLE;
    adc.Init.DownSamplerConfig.DataWidth = ADC_DS_DATA_WIDTH_12_BIT;
    adc.Init.DownSamplerConfig.DataRatio = ADC_DS_RATIO_16;
    ADC_ChannelConfTypeDef channel = {
        .Channel=ADC_CHANNEL_VINM3, .Rank=ADC_RANK_1,
        // Cover a fresh AA. HAL sets the nominal 1/2 gain for this range.
        .VoltRange=ADC_VIN_RANGE_2V4, .CalibrationPoint.Number=ADC_CALIB_POINT_1
    };
    bool ok = HAL_ADC_Init(&adc) == HAL_OK && HAL_ADC_ConfigChannel(&adc, &channel) == HAL_OK &&
              HAL_ADC_Start(&adc) == HAL_OK && HAL_ADC_PollForConversion(&adc, 20) == HAL_OK;
    uint32_t raw = ok ? HAL_ADC_GetValue(&adc) : 4096;
#ifdef READ_ONLY_PROBE
    trace.adc_raw = raw;
#endif
    HAL_ADC_Stop(&adc);
    HAL_ADC_DeInit(&adc);
    if (raw > 4095) {
        HAL_GPIO_WritePin(GPIOA, led_r_Pin, GPIO_PIN_SET);
        HAL_Delay(600);
        HAL_GPIO_WritePin(GPIOA, led_r_Pin, GPIO_PIN_RESET);
        return;
    }
    // Hardware inverts single-negative VINM3 before downsampling.
    unsigned mv = (raw * 2400 + 2048) / 4096;
    unsigned pct = battery_percent(mv);
#ifdef READ_ONLY_PROBE
    trace.battery_mv = mv;
#endif
    uint16_t color = pct >= 50 ? led_g_Pin : pct >= 25 ? led_r_Pin | led_g_Pin : led_r_Pin;
    for (unsigned count = 1 + pct / 25; count; count--) {
        HAL_GPIO_WritePin(GPIOA, color, GPIO_PIN_SET);
        HAL_Delay(150);
        HAL_GPIO_WritePin(GPIOA, color, GPIO_PIN_RESET);
        if (count > 1) HAL_Delay(180);
    }
}

static void radio_init(void)
{
    RCC_OscInitTypeDef osc = {.OscillatorType=RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_LSE,
                              .HSEState=RCC_HSE_ON, .LSEState=RCC_LSE_ON};
    RCC_ClkInitTypeDef clk = {.SYSCLKSource=RCC_SYSCLKSOURCE_RC64MPLL,
                              .SYSCLKDivider=RCC_RC64MPLL_DIV2};
    RCC_PeriphCLKInitTypeDef periph = {.PeriphClockSelection=RCC_PERIPHCLK_SMPS,
                                       .SmpsDivSelection=RCC_SMPSCLK_DIV4};
    if (HAL_RCC_OscConfig(&osc) || HAL_RCC_ClockConfig(&clk, FLASH_WAIT_STATES_0) ||
        HAL_RCCEx_PeriphCLKConfig(&periph)) Error_Handler();

    // One-shot hardware backstop during an action only. Reset disarms it.
    guard.Instance = IWDG;
    guard.Init.Prescaler = IWDG_PRESCALER_256;
    guard.Init.Window = IWDG_WINDOW_DISABLE;
    guard.Init.Reload = 4095;
    if (HAL_IWDG_Init(&guard)) Error_Handler();
    __HAL_RCC_RADIO_FORCE_RESET();
    __HAL_RCC_RADIO_RELEASE_RESET();
    __HAL_RCC_RADIO_CLK_ENABLE();
    RADIO_HandleTypeDef radio = {.Instance=RADIO};
    HAL_RADIO_Init(&radio);
    while (LL_RADIO_TIMER_GetAbsoluteTime(WAKEUP) < 0x10) {}
    RADIO_TIMER_InitTypeDef timer = {.XTAL_StartupTime=320};
    HAL_RADIO_TIMER_Init(&timer);
    pka.Instance = PKA;
    if (HAL_PKA_Init(&pka)) Error_Handler();
    const IRQn_Type irq[] = {RADIO_TIMER_CPU_WKUP_IRQn, RADIO_TIMER_ERROR_IRQn,
                             RADIO_TXRX_IRQn, RADIO_TXRX_SEQ_IRQn, PKA_IRQn};
    for (unsigned i = 0; i < sizeof irq / sizeof *irq; i++) {
        HAL_NVIC_SetPriority(irq[i], irq[i] == PKA_IRQn, 0);
        HAL_NVIC_EnableIRQ(irq[i]);
    }
    if (HW_RNG_Init() != HW_RNG_SUCCESS) Error_Handler();
    HW_AES_Init();
    HW_PKA_Init();
}

int main(void)
{
    HAL_Init();
    board_init();
    bool on = false;
#ifndef READ_ONLY_PROBE
    Action action = read_action();
    if (action == BATTERY) show_battery();
    if (action != LIGHTS_OFF && action != LIGHTS_ON) NVIC_SystemReset();
    on = action == LIGHTS_ON;
#endif
    trace = (Diagnostics){.magic=0x4e554c54, .phase=1};
#ifdef READ_ONLY_PROBE
    show_battery();
#endif
    radio_init();
    bool ok = control_lights(on);
    trace.result = ok ? 1 : 2;
    HAL_GPIO_WritePin(GPIOA, ok ? led_g_Pin : led_r_Pin, GPIO_PIN_SET);
    HAL_Delay(100);
    HAL_GPIO_WritePin(GPIOA, led_g_Pin | led_r_Pin, GPIO_PIN_RESET);
#ifdef READ_ONLY_PROBE
    // Leave time to read diagnostic counters via SWD. No writes in this build.
    for (;;) { HAL_IWDG_Refresh(&guard); __WFI(); }
#endif
    // Discard all BLE state and timers. Boot always waits for a fresh press.
    NVIC_SystemReset();
}
