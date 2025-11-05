/* USER CODE BEGIN Header */
/**
  *******************************************************************************
  * @file           : main.c
  * @brief          : Microcontroller Piano (7 keys + record/playback)
  *******************************************************************************
  * Overview:
  * - Hardware
  *   - Buzzer output: PB8 (TIM4_CH3 PWM)
  *   - Status LED: PB9
  *   - Record button: PF12 (CN7 D8)
  *   - Piano keys (CN7 D1..D7 → C4..B4):
  *     D1=PG14(C), D2=PF15(D), D3=PE13(E), D4=PF14(F), D5=PE11(G), D6=PE9(A), D7=PF13(B)
  *
  * - Software architecture
  *   - Simple square‑wave synth with TIM4: frequency set by ARR, 50% duty by CCR.
  *   - Key scanner: reads 7 GPIOs (active‑high with pulldown), finds first pressed key.
  *   - Debounce: small time‑based filter (DEBOUNCE_MS) to stabilize note changes.
  *   - Modes:
  *     • Live: plays pressed note immediately; LED solid when active, slow blink idle.
  *     • Record (5s): samples note index every STEP_MS (5 ms), with debounced input.
  *     • Playback: replays recorded indices with same timing; LED indicates activity.
  *
  * - Flow
  *   - Init clocks, GPIO, TIM4 PWM; start PWM; set initial LED and record state.
  *   - Main loop handles record edge, recording/playback timing, and live mode.
  *******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* --- Music notes (Hz) --- */
#define NOTE_C4  261u
#define NOTE_D4  293u
#define NOTE_E4  329u
#define NOTE_F4  349u
#define NOTE_G4  392u
#define NOTE_A4  440u
#define NOTE_B4  493u

/* Recording parameters */
#define STEP_MS        5u          /* sample/playback step */
#define RECORD_MS      5000u       /* total record time */
#define REC_SLOTS      (RECORD_MS/STEP_MS) /* 1000 slots */

/* PWM timer base:
 * APB1 prescaler = 2 -> TIM4 clk = 2*PCLK1 = 96 MHz
 * PSC is set to 95 in CubeMX -> timer tick = 96MHz / (95+1) = 1 MHz
 * Period (ARR) for frequency f: ARR = (1e6 / f) - 1
 */
#define TIMCLK_TICK_HZ 1000000u
#define DEBOUNCE_MS     8u

/* Fallback pin aliases (only used if main.h is not visible) */
#ifndef BUTTON_C_Pin
#define BUTTON_C_Pin        GPIO_PIN_14
#define BUTTON_C_GPIO_Port  GPIOG
#endif
#ifndef BUTTON_D_Pin
#define BUTTON_D_Pin        GPIO_PIN_15
#define BUTTON_D_GPIO_Port  GPIOF
#endif
#ifndef BUTTON_E_Pin
#define BUTTON_E_Pin        GPIO_PIN_13
#define BUTTON_E_GPIO_Port  GPIOE
#endif
#ifndef BUTTON_F_Pin
#define BUTTON_F_Pin        GPIO_PIN_14
#define BUTTON_F_GPIO_Port  GPIOF
#endif
#ifndef BUTTON_G_Pin
#define BUTTON_G_Pin        GPIO_PIN_11
#define BUTTON_G_GPIO_Port  GPIOE
#endif
#ifndef BUTTON_A_Pin
#define BUTTON_A_Pin        GPIO_PIN_9
#define BUTTON_A_GPIO_Port  GPIOE
#endif
#ifndef BUTTON_B_Pin
#define BUTTON_B_Pin        GPIO_PIN_13
#define BUTTON_B_GPIO_Port  GPIOF
#endif
#ifndef Record_switch_Pin
#define Record_switch_Pin        GPIO_PIN_12
#define Record_switch_GPIO_Port  GPIOF
#endif
#ifndef driving_an_LED_Pin
#define driving_an_LED_Pin       GPIO_PIN_9
#define driving_an_LED_GPIO_Port GPIOB
#endif

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
#if defined ( __ICCARM__ ) /*!< IAR Compiler */
#pragma location=0x2007c000
ETH_DMADescTypeDef  DMARxDscrTab[ETH_RX_DESC_CNT]; /* Ethernet Rx DMA Descriptors */
#pragma location=0x2007c0a0
ETH_DMADescTypeDef  DMATxDscrTab[ETH_TX_DESC_CNT]; /* Ethernet Tx DMA Descriptors */

#elif defined ( __CC_ARM )  /* MDK ARM Compiler */

__attribute__((at(0x2007c000))) ETH_DMADescTypeDef  DMARxDscrTab[ETH_RX_DESC_CNT]; /* Ethernet Rx DMA Descriptors */
__attribute__((at(0x2007c0a0))) ETH_DMADescTypeDef  DMATxDscrTab[ETH_TX_DESC_CNT]; /* Ethernet Tx DMA Descriptors */

#elif defined ( __GNUC__ ) /* GNU Compiler */

ETH_DMADescTypeDef DMARxDscrTab[ETH_RX_DESC_CNT] __attribute__((section(".RxDecripSection"))); /* Ethernet Rx DMA Descriptors */
ETH_DMADescTypeDef DMATxDscrTab[ETH_TX_DESC_CNT] __attribute__((section(".TxDecripSection")));   /* Ethernet Tx DMA Descriptors */
#endif

/* Only TIM4 PWM is required for audio output; keep a stub for TIM3 to satisfy IT handlers */
TIM_HandleTypeDef htim3; /* stub: not initialized or used */
TIM_HandleTypeDef htim4;
UART_HandleTypeDef huart3; /* ST-LINK VCP for remote control */

/* USER CODE BEGIN PV */
/* runtime state */
static const uint16_t kNotesHz[7] = {
  NOTE_C4, NOTE_D4, NOTE_E4, NOTE_F4, NOTE_G4, NOTE_A4, NOTE_B4
};
static GPIO_TypeDef* const BTN_PORTS[7] = {
  GPIOG, GPIOF, GPIOE, GPIOF, GPIOE, GPIOE, GPIOF
};
static const uint16_t BTN_PINS[7] = {
  BUTTON_C_Pin, BUTTON_D_Pin, BUTTON_E_Pin, BUTTON_F_Pin, BUTTON_G_Pin, BUTTON_A_Pin, BUTTON_B_Pin
};
/* prev_idx not needed in simplified loop */
static uint32_t t_idle_blink = 0;
static uint8_t  current_note_idx = 0xFFU;
static uint32_t t_release_guard  = 0U;
/* Simple recording state */
static uint8_t  rec_buf[REC_SLOTS];    /* stores 0..6 (note index) or 0xFF for silence */
static uint16_t rec_i = 0, play_i = 0;
static uint8_t  recording = 0, playing = 0;
static uint8_t  rec_prev = 0;
static GPIO_PinState rec_idle_state;
static uint32_t t_last_step = 0;
static uint8_t remote_active = 0; /* Flag to gate local modes during remote control */
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM4_Init(void);
static void MX_USART3_UART_Init(void);
static inline void buzzer_off(void);
static inline void buzzer_set_freq(uint32_t hz);
static uint8_t read_keys_get_index(void);
static uint8_t read_keys_get_index_debounced(void);
static void buzzer_gpio_selftest(void);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* Set square‑wave PWM frequency for requested note
 * - ARR: sets period (tick rate is TIMCLK_TICK_HZ)
 * - CCR3: sets duty (here 50%: ARR/2)
 * - Counter reset ensures immediate update
 */

static inline void buzzer_set_freq(uint32_t hz)

{

  if (hz == 0U) {

    buzzer_off();

    return;

  }

  uint32_t arr = (TIMCLK_TICK_HZ / hz);

  if (arr < 2U) arr = 2U;

  __HAL_TIM_SET_AUTORELOAD(&htim4, arr - 1U);

  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, arr / 2U);
  __HAL_TIM_SET_COUNTER(&htim4, 0U);

}

static inline void buzzer_off(void)

{

  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, 0U);

  HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_RESET);

}


/* Returns 0..6 for C..B; 0xFF if none (active‑high inputs with pulldown) */

static uint8_t read_keys_get_index(void)

{

  for (uint8_t i = 0; i < 7; ++i) {

    if (HAL_GPIO_ReadPin(BTN_PORTS[i], BTN_PINS[i]) == GPIO_PIN_SET) {

      return i;

    }

  }

  return 0xFFU;

}

/* Debounced key index: waits DEBOUNCE_MS for stable change */
static uint8_t read_keys_get_index_debounced(void)

{

  static uint8_t candidate = 0xFFU;
  static uint8_t stable    = 0xFFU;
  static uint32_t t_mark   = 0U;

  uint8_t raw = read_keys_get_index();
  if (raw != candidate) {
    candidate = raw;
    t_mark = HAL_GetTick();
  } else {
    if ((uint32_t)(HAL_GetTick() - t_mark) >= DEBOUNCE_MS) {
      stable = candidate;
    }
  }
  return stable;
}


static void buzzer_gpio_selftest(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  HAL_GPIO_DeInit(GPIOB, GPIO_PIN_8);

  GPIO_InitStruct.Pin = GPIO_PIN_8;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_SET);
  HAL_Delay(200);
  HAL_GPIO_WritePin(GPIOB, GPIO_PIN_8, GPIO_PIN_RESET);
  HAL_Delay(50);

  HAL_GPIO_DeInit(GPIOB, GPIO_PIN_8);
}

/* Simplified synth: PWM frequency is set directly; no timer ISR needed */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();            /* Configure GPIO and piano inputs */
  buzzer_gpio_selftest();    /* Quick GPIO test on PB8 */
  MX_TIM4_Init();            /* Configure PWM for buzzer */
  MX_USART3_UART_Init();     /* Configure UART3 for remote control */
  /* Start PWM channel for audio */
  if (HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_3) != HAL_OK) {
    Error_Handler();
  }
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_3, 0U);
  /* Init record switch idle polarity and timing base */
  rec_idle_state = HAL_GPIO_ReadPin(Record_switch_GPIO_Port, Record_switch_Pin);
  t_last_step = HAL_GetTick();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* Poll for remote command (single byte) */
    uint8_t rx_byte;
    if (HAL_UART_Receive(&huart3, &rx_byte, 1, 0) == HAL_OK) {
      /* LED-only commands: uppercase 'L' on, lowercase 'l' off, 'T' toggle */
      if (rx_byte == 'L') {
        HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_SET);
      } else if (rx_byte == 'l') {
        HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_RESET);
      } else if (rx_byte == 'T') {
        HAL_GPIO_TogglePin(GPIOB, driving_an_LED_Pin);
      } else {
        /* Note commands: 'c'..'b' play, '0'/'x' stop */
        uint8_t idx = 0xFFU;
        switch (rx_byte) {
          case 'c': idx = 0; break;
          case 'd': idx = 1; break;
          case 'e': idx = 2; break;
          case 'f': idx = 3; break;
          case 'g': idx = 4; break;
          case 'a': idx = 5; break;
          case 'b': idx = 6; break;
          case '0': case 'x': idx = 0xFFU; break;
          default: break;
        }
        if (idx != 0xFFU) {
          buzzer_set_freq(kNotesHz[idx]);
          HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_SET);
          remote_active = 1;
        } else {
          buzzer_off();
          remote_active = 0;
        }
      }
    }

    if (remote_active) {
      continue; /* Skip local handling during remote control */
    }

    /* --- Record/playback mode handling --- */
    uint8_t rec_sw   = (HAL_GPIO_ReadPin(Record_switch_GPIO_Port, Record_switch_Pin) != rec_idle_state);
    uint8_t rec_edge = (rec_sw && !rec_prev);
    rec_prev = rec_sw;
    uint32_t now = HAL_GetTick();

    /* Edge on record button starts a fresh 5s recording */
    if (rec_edge && !recording && !playing) {
      /* start a fresh 5s recording */
      memset(rec_buf, 0xFF, sizeof(rec_buf));
      rec_i = 0;
      recording = 1;
      t_last_step = now;
    }

    /* Recording: sample debounced key every STEP_MS, live monitor gated on changes */
    if (recording) {
      if ((uint32_t)(now - t_last_step) >= STEP_MS) {
        t_last_step += STEP_MS;
        uint8_t idx = read_keys_get_index_debounced();
        rec_buf[rec_i++] = idx;
        {
          static uint8_t monitor_prev = 0xFFU;
          if (idx != monitor_prev) {
            if (idx != 0xFFU) {
              buzzer_set_freq(kNotesHz[idx]);
              HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_SET);
            } else {
              buzzer_off();
            }
            monitor_prev = idx;
          }
        }
        if (rec_i >= REC_SLOTS) {
          recording = 0;
          playing = 1;
          play_i = 0;
          t_last_step = now;
          buzzer_off();
        }
      }
      continue; /* skip normal live mode while recording */
    }

    /* Playback: output recorded indices using same timing; LED indicates activity */
    if (playing) {
      if ((uint32_t)(now - t_last_step) >= STEP_MS) {
        t_last_step += STEP_MS;
        uint8_t idx = rec_buf[play_i++];
        {
          static uint8_t play_prev = 0xFFU;
          if (idx != play_prev) {
            if (idx != 0xFFU) {
              buzzer_set_freq(kNotesHz[idx]);
              HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_SET);
            } else {
              buzzer_off();
              HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_RESET);
            }
            play_prev = idx;
          }
        }
        if (play_i >= REC_SLOTS) {
          playing = 0;
          buzzer_off();
          HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_RESET);
        }
      }
      continue; /* skip live mode while playing back */
    }

    /* --- Normal live piano mode --- */
    {
      /* Immediate note-on; release after a short guard */
      uint8_t raw = read_keys_get_index();
      if (raw != 0xFFU) {
        if (raw != current_note_idx) {
          buzzer_set_freq(kNotesHz[raw]);
          current_note_idx = raw;
        }
        HAL_GPIO_WritePin(GPIOB, driving_an_LED_Pin, GPIO_PIN_SET);
        t_release_guard = now;
      } else {
        if ((uint32_t)(now - t_release_guard) >= DEBOUNCE_MS) {
          current_note_idx = 0xFFU;
          buzzer_off();
        }
        if ((uint32_t)(now - t_idle_blink) >= 500U) {
          t_idle_blink = now;
          HAL_GPIO_TogglePin(GPIOB, driving_an_LED_Pin);
        }
      }
    }
  }
  /* USER CODE END WHILE */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure LSE Drive Capability
  */
  HAL_PWR_EnableBkUpAccess();

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_BYPASS;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 4;
  RCC_OscInitStruct.PLL.PLLN = 96;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  RCC_OscInitStruct.PLL.PLLR = 2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Activate the Over-Drive mode
  */
  if (HAL_PWREx_EnableOverDrive() != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_3) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ETH Initialization Function
  * @param None
  * @retval None
  */
/* ETH not used */

/**
  * @brief TIM3 Initialization Function
  * @param None
  * @retval None
  */
/* TIM3 not used */

/**
  * @brief TIM4 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM4_Init(void)
{

  /* USER CODE BEGIN TIM4_Init 0 */

  /* USER CODE END TIM4_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM4_Init 1 */

  /* USER CODE END TIM4_Init 1 */
  htim4.Instance = TIM4;
  htim4.Init.Prescaler = 95;
  htim4.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim4.Init.Period = 65535;
  htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim4, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim4, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_3) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM4_Init 2 */

  /* USER CODE END TIM4_Init 2 */
  HAL_TIM_MspPostInit(&htim4);

}

/**
  * @brief USART3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART3_UART_Init(void)
{

  /* USER CODE BEGIN USART3_Init 0 */

  /* USER CODE END USART3_Init 0 */

  /* USER CODE BEGIN USART3_Init 1 */

  /* USER CODE END USART3_Init 1 */
  huart3.Instance = USART3;
  huart3.Init.BaudRate = 115200;
  huart3.Init.WordLength = UART_WORDLENGTH_8B;
  huart3.Init.StopBits = UART_STOPBITS_1;
  huart3.Init.Parity = UART_PARITY_NONE;
  huart3.Init.Mode = UART_MODE_TX_RX;
  huart3.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart3.Init.OverSampling = UART_OVERSAMPLING_16;
  huart3.Init.OneBitSampling = UART_ONEBIT_SAMPLING_DISABLED;
  huart3.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart3) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART3_Init 2 */

  /* USER CODE END USART3_Init 2 */

}

/**
  * @brief USB_OTG_FS Initialization Function
  * @param None
  * @retval None
  */
/* USB OTG FS not used */

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOB, LD1_Pin|LD3_Pin|LD2_Pin|driving_an_LED_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(USB_PowerSwitchOn_GPIO_Port, USB_PowerSwitchOn_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : USER_Btn_Pin */
  GPIO_InitStruct.Pin = USER_Btn_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_RISING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(USER_Btn_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pins : LD1_Pin LD3_Pin LD2_Pin driving_an_LED_Pin */
  GPIO_InitStruct.Pin = LD1_Pin|LD3_Pin|LD2_Pin|driving_an_LED_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* Piano keys on GPIOF: B, F, D; plus Record PF12 (use pull-downs; press drives high) */
  GPIO_InitStruct.Pin = BUTTON_B_Pin|BUTTON_F_Pin|BUTTON_D_Pin|Record_switch_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLDOWN;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  /* Piano keys on GPIOE: A, E, G (use pull-downs) */
  GPIO_InitStruct.Pin = BUTTON_A_Pin|BUTTON_E_Pin|BUTTON_G_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLDOWN;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /* Piano key on GPIOG: C (use pull-down) */
  GPIO_InitStruct.Pin = BUTTON_C_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLDOWN;
  HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);

  /*Configure GPIO pin : USB_PowerSwitchOn_Pin */
  GPIO_InitStruct.Pin = USB_PowerSwitchOn_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(USB_PowerSwitchOn_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : USB_OverCurrent_Pin */
  GPIO_InitStruct.Pin = USB_OverCurrent_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(USB_OverCurrent_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
