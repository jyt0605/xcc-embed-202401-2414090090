/*==============================================================================
 * main.c —— ??4 PWM??????????(????????)
 *
 * ?????
 *   1. ?? CubeMX ? 02 ????? Generate Code(?????)
 *   2. ????????????? Core/Src/main.c
 *   3. ????(stm32f4xx_it.c?tim.c?gpio.c?main.h?stm32f4xx_hal_msp.c)??????
 *   4. Keil ? Rebuild ? Load ? ????
 *============================================================================*/

#include "main.h"

/*---------------- ???? ----------------*/
#define BREATH_CCR_MAX       800u
#define BREATH_STEP            4u     /* ? 4s ???? 4 ?? 2 */
#define BREATH_INTERVAL_MS     5u
#define BLINK_INTERVAL_MS    500u
#define KEY_DEBOUNCE_MS       20u

typedef enum { MODE_CONST = 0, MODE_BLINK = 1, MODE_BREATH = 2 } LedMode_t;
typedef enum { KEY_IDLE = 0, KEY_PRESS_DEB, KEY_PRESSED, KEY_RELEASE_DEB } KeyState_t;

/*---------------- ??:extern ?? tim.c ??????,???????? ----------------*/
/* ??:stm32f4xx_it.c ? TIM6_DAC_IRQHandler ?? HAL_TIM_IRQHandler(&htim6),
   ??? tim.c ?????? htim6??????????,
   ?? L6200E ????,??????????????? TIM6 ?????????? */
extern TIM_HandleTypeDef htim6;
extern TIM_HandleTypeDef htim10;

/*---------------- ????????:volatile ----------------*/
static volatile uint32_t s_ms_tick   = 0u;   /* TIM6 ? 1 ms +1 */
static volatile uint8_t  s_key_event = 0u;   /* EXTI ?????? */

/*---------------- ??????? ----------------*/
static uint32_t  s_last_tick   = 0u;
static uint32_t  s_effect_tick = 0u;
static LedMode_t s_mode        = MODE_CONST;
static uint16_t  s_ccr         = BREATH_CCR_MAX;
static int8_t    s_dir         = 1;
static uint8_t   s_blink_high  = 0u;
static uint8_t   s_auto_enable = 1u;
static KeyState_t s_key_state  = KEY_IDLE;
static uint16_t   s_key_cnt    = 0u;

/*==================== ???? ====================*/

/* ??????????:?????"?+?"??,????? */
static uint8_t Key_TakeEvent(void)
{
    uint8_t ev;
    __disable_irq();
    ev = s_key_event;
    s_key_event = 0u;
    __enable_irq();
    return ev;
}

static void WriteCCR(uint16_t ccr)
{
    s_ccr = ccr;
    __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, s_ccr);
}

/* ????????/??/????,????????? */
static void ResetEffect(void)
{
    s_effect_tick = s_ms_tick;
    s_blink_high = 0u;
    if (s_mode == MODE_CONST)      WriteCCR(BREATH_CCR_MAX);
    else if (s_mode == MODE_BLINK) WriteCCR(0u);
    else { s_dir = 1; WriteCCR(0u); }
}

static void APP_SetMode(LedMode_t mode)
{
    s_mode = mode;
    ResetEffect();
}

/* ?????:? 1 ms ???? */
static void Key_Process(void)
{
    uint8_t pin_low = (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_0) == GPIO_PIN_RESET);

    switch (s_key_state)
    {
    case KEY_IDLE:
        if (Key_TakeEvent()) { s_key_cnt = 0u; s_key_state = KEY_PRESS_DEB; }
        break;
    case KEY_PRESS_DEB:
        if (pin_low) {
            if (++s_key_cnt >= KEY_DEBOUNCE_MS) {
                APP_SetMode((LedMode_t)((s_mode + 1u) % 3u));
                s_key_cnt = 0u;
                s_key_state = KEY_PRESSED;
            }
        } else { s_key_cnt = 0u; s_key_state = KEY_IDLE; }
        break;
    case KEY_PRESSED:
        if (!pin_low) { s_key_cnt = 0u; s_key_state = KEY_RELEASE_DEB; }
        break;
    case KEY_RELEASE_DEB:
        if (!pin_low) {
            if (++s_key_cnt >= KEY_DEBOUNCE_MS) { s_key_cnt = 0u; s_key_state = KEY_IDLE; }
        } else { s_key_cnt = 0u; s_key_state = KEY_PRESSED; }
        break;
    default:
        s_key_state = KEY_IDLE;
        break;
    }
}

/* ??:???,??????? CCR1 */
static void LedEffect_Process(void)
{
    if (!s_auto_enable) return;

    switch (s_mode)
    {
    case MODE_CONST:
        break;
    case MODE_BLINK:
        if ((s_ms_tick - s_effect_tick) >= BLINK_INTERVAL_MS) {
            s_effect_tick = s_ms_tick;
            s_blink_high = !s_blink_high;
            WriteCCR(s_blink_high ? BREATH_CCR_MAX : 0u);
        }
        break;
    case MODE_BREATH:
        if ((s_ms_tick - s_effect_tick) >= BREATH_INTERVAL_MS) {
            s_effect_tick = s_ms_tick;
            if (s_dir > 0) {
                if (s_ccr + BREATH_STEP >= BREATH_CCR_MAX) { WriteCCR(BREATH_CCR_MAX); s_dir = -1; }
                else WriteCCR((uint16_t)(s_ccr + BREATH_STEP));
            } else {
                if (s_ccr <= BREATH_STEP) { WriteCCR(0u); s_dir = 1; }
                else WriteCCR((uint16_t)(s_ccr - BREATH_STEP));
            }
        }
        break;
    default:
        break;
    }
}

/*==================== ?????? ====================*/
static void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState = RCC_HSE_ON;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLM = 8;
    RCC_OscInitStruct.PLL.PLLN = 336;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;   /* 168 MHz */
    RCC_OscInitStruct.PLL.PLLQ = 7;               /* 48 MHz USB */
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) Error_Handler();

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;     /* HCLK  168 */
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;      /* PCLK1  42 -> TIM6  84 */
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;      /* PCLK2  84 -> TIM10 168 */
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK) Error_Handler();
}

/*==================== ????? ====================*/

/* PE0:EXTI0 ???,??;? SYSCFG ? EXTI0 NVIC */
static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();

    GPIO_InitStruct.Pin = GPIO_PIN_0;
    GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
    GPIO_InitStruct.Pull = GPIO_PULLUP;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

    HAL_NVIC_SetPriority(EXTI0_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(EXTI0_IRQn);
}

/* TIM6:84 MHz, PSC=83, ARR=999 -> 1 ms ???? */
static void MX_TIM6_Init(void)
{
    TIM_ClockConfigTypeDef sClockSourceConfig = {0};
    TIM_MasterConfigTypeDef sMasterConfig = {0};

    __HAL_RCC_TIM6_CLK_ENABLE();

    htim6.Instance = TIM6;
    htim6.Init.Prescaler = 83;
    htim6.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim6.Init.Period = 999;
    htim6.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim6.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    if (HAL_TIM_Base_Init(&htim6) != HAL_OK) Error_Handler();

    sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
    if (HAL_TIM_ConfigClockSource(&htim6, &sClockSourceConfig) != HAL_OK) Error_Handler();

    sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
    sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
    if (HAL_TIMEx_MasterConfigSynchronization(&htim6, &sMasterConfig) != HAL_OK) Error_Handler();

    HAL_NVIC_SetPriority(TIM6_DAC_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(TIM6_DAC_IRQn);
}

/* TIM10_CH1:168 MHz, PSC=20, ARR=799 -> 10 kHz PWM, Mode1, ???, ???, PF6/AF3 */
static void MX_TIM10_Init(void)
{
    TIM_ClockConfigTypeDef sClockSourceConfig = {0};
    TIM_OC_InitTypeDef sConfigOC = {0};
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_TIM10_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    htim10.Instance = TIM10;
    htim10.Init.Prescaler = 20;
    htim10.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim10.Init.Period = 799;
    htim10.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim10.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
    if (HAL_TIM_Base_Init(&htim10) != HAL_OK) Error_Handler();

    sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
    if (HAL_TIM_ConfigClockSource(&htim10, &sClockSourceConfig) != HAL_OK) Error_Handler();
    if (HAL_TIM_PWM_Init(&htim10) != HAL_OK) Error_Handler();

    sConfigOC.OCMode = TIM_OCMODE_PWM1;
    sConfigOC.Pulse = 0;
    sConfigOC.OCPolarity = TIM_OCPOLARITY_LOW;       /* ???:??? LED,CCR1 ???? */
    sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
    if (HAL_TIM_PWM_ConfigChannel(&htim10, &sConfigOC, TIM_CHANNEL_1) != HAL_OK) Error_Handler();

    /* PF6 -> TIM10_CH1 ? AF3 ?? */
    GPIO_InitStruct.Pin = GPIO_PIN_6;
    GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull = GPIO_NOPULL;
    GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF3_TIM10;
    HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);
}

/*==================== ??? ====================*/
int main(void)
{
    HAL_Init();
    SystemClock_Config();
    MX_GPIO_Init();
    MX_TIM6_Init();
    MX_TIM10_Init();

    /* ??????,??? TIM6 ??? TIM10 PWM */
    s_auto_enable = 1u;
    s_last_tick = s_ms_tick;
    APP_SetMode(MODE_CONST);
    HAL_TIM_Base_Start_IT(&htim6);
    HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1);

    while (1)
    {
        /* ? 1 ms ????:??/??? + ????,????? */
        if (s_ms_tick == s_last_tick) continue;
        s_last_tick = s_ms_tick;
        Key_Process();
        LedEffect_Process();
    }
}

/*==================== HAL ??(???????) ====================*/
void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == GPIO_PIN_0) s_key_event = 1u;   /* ??????? */
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6) s_ms_tick++;        /* ????? */
}

/*==================== ???? ====================*/
void Error_Handler(void)
{
    __disable_irq();
    while (1) { }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file; (void)line;
}
#endif
