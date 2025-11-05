OK AT THE END ALL THE PROCESS WE USED and did  WITH MX  STM32CUBEMX  it got change 
DAC option didnt work
and at the end I just used a simple PWM  



/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "string.h"
#include <math.h>
#include <stdint.h>   // for int8_t

/* USER CODE BEGIN Includes */
/* USER CODE END Includes */

/* Private variables ---------------------------------------------------------*/
TIM_HandleTypeDef htim4;

/* USER CODE BEGIN PV */
// Pianonoter C4..B4
static const float noteHz[7] = {261.63f, 293.66f, 329.63f, 349.23f, 392.0f, 440.0f, 493.88f};

// D1..D7 -> porter/pinner (dine valg)
GPIO_TypeDef* BTN_PORT[7] = {GPIOG, GPIOF, GPIOE, GPIOF, GPIOE, GPIOE, GPIOF};
uint16_t      BTN_PIN [7] = {GPIO_PIN_14, GPIO_PIN_15, GPIO_PIN_13, GPIO_PIN_14,
                             GPIO_PIN_11, GPIO_PIN_9,  GPIO_PIN_13};

/* ----- ENKELT OPPTAK/AVSPILLING (uten enum/switch) ----- */
#define SAMPLE_MS   10u                   // tidsraster
#define REC_MS      5000u                 // opptakslengde
#define REC_N       (REC_MS / SAMPLE_MS)  // 500

static int8_t   rec_buf[REC_N];           // -1 = pause, ellers 0..6 (noteindex)
static uint16_t rec_i = 0;
static uint32_t t_next = 0;

/* "Mode" uten enum */
#define MODE_IDLE  0
#define MODE_REC   1
#define MODE_PLAY  2
static int mode = MODE_IDLE;

/* D8 = PF12 (pull-up) */
#define REC_BTN_PORT  GPIOF
#define REC_BTN_PIN   GPIO_PIN_12
static GPIO_PinState rec_btn_prev;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_TIM4_Init(void);

/* USER CODE BEGIN PFP */
/* Setter tonen fra noteindeks (0..6) eller -1 for stillhet) */
static inline void set_note_from_index(int idx) {
  if (idx < 0) { TIM4->CCR3 = 0; return; }
  const double f_sys = 96000000.0;         // 96 MHz
  const uint32_t PSC = 95;                 // 1 MHz teller
  double f_PWM = noteHz[idx];
  uint32_t ARR = (uint32_t)((f_sys / (f_PWM * (PSC + 1.0))) - 1.0 + 0.5);
  TIM4->ARR  = ARR;
  TIM4->CCR3 = (ARR + 1U) / 2U;            // ~50 % duty
}
/* USER CODE END PFP */

/* USER CODE BEGIN 0 */
/* USER CODE END 0 */

int main(void)
{
  /* MCU Configuration--------------------------------------------------------*/
  HAL_Init();
  SystemClock_Config();

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_TIM4_Init();

  /* USER CODE BEGIN 2 */
  /* Slå på PWM på PB8 (TIM4_CH3). Start stille ved CCR=0 */
  HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_3);
  TIM4->CCR3 = 0;   // ~0% duty => lyd av

  /* Opptaksstate init */
  rec_btn_prev = HAL_GPIO_ReadPin(REC_BTN_PORT, REC_BTN_PIN);
  mode = MODE_IDLE;
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* Enkelt “scan”: første trykk på knapp dominerer (aktiv-lav) */
    int trykk = -1;
    for (int i = 0; i < 7; i++) {
      if (HAL_GPIO_ReadPin(BTN_PORT[i], BTN_PIN[i]) == GPIO_PIN_RESET) { // trykket
        trykk = i;
        break;
      }
    }

    /* Ikke la live-piano overstyre når vi spiller av */
    if (mode != MODE_PLAY) {
      if (trykk >= 0) {
        /* Regn ARR fra ønsket frekvens (PSC=95 => 1 MHz teller) */
        const double f_sys = 96000000.0;
        const uint32_t PSC = 95;
        double f_PWM = noteHz[trykk];
        uint32_t ARR = (uint32_t)((f_sys / (f_PWM * (PSC + 1.0))) - 1.0 + 0.5);

        TIM4->ARR  = ARR;
        TIM4->CCR3 = (ARR + 1U) / 2U;      // ~50 % duty
      } else {
        TIM4->CCR3 = 0;                     // stillhet i IDLE/REC når ingen tast
      }
    }

    /* Start opptak på FALLENDE kant når vi er i idle */
    GPIO_PinState rec_btn_now = HAL_GPIO_ReadPin(REC_BTN_PORT, REC_BTN_PIN);
    if (mode == MODE_IDLE && rec_btn_prev == GPIO_PIN_SET && rec_btn_now == GPIO_PIN_RESET) {
      mode   = MODE_REC;
      rec_i  = 0;
      t_next = HAL_GetTick();               // første sample nå
    }
    rec_btn_prev = rec_btn_now;

    /* MODE_REC (uten switch) */
    if (mode == MODE_REC) {
      uint32_t now = HAL_GetTick();
      if ((int32_t)(now - t_next) >= 0) {
        rec_buf[rec_i] = (int8_t)trykk;    // lagre -1 hvis pause
        rec_i++;
        t_next += SAMPLE_MS;
        if (rec_i >= REC_N) {
          mode   = MODE_PLAY;
          rec_i  = 0;
          t_next = HAL_GetTick();
        }
      }
    }

    /* MODE_PLAY (uten switch) */
    if (mode == MODE_PLAY) {
      uint32_t now = HAL_GetTick();
      if ((int32_t)(now - t_next) >= 0) {
        set_note_from_index(rec_buf[rec_i]);
        rec_i++;
        t_next += SAMPLE_MS;
        if (rec_i >= REC_N) {
          TIM4->CCR3 = 0;                   // stopp lyd
          mode = MODE_IDLE;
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

  HAL_PWR_EnableBkUpAccess();
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3); // riktig makro

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_BYPASS;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 4;
  RCC_OscInitStruct.PLL.PLLN = 96;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  RCC_OscInitStruct.PLL.PLLR = 2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) { Error_Handler(); }

  if (HAL_PWREx_EnableOverDrive() != HAL_OK) { Error_Handler(); }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_3) != HAL_OK) { Error_Handler(); }
}

/**
  * @brief TIM4 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM4_Init(void)
{
  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  htim4.Instance = TIM4;
  htim4.Init.Prescaler = 95;
  htim4.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim4.Init.Period = 2000;
  htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  HAL_TIM_Base_Init(&htim4);

  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  HAL_TIM_ConfigClockSource(&htim4, &sClockSourceConfig);

  HAL_TIM_PWM_Init(&htim4);

  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  HAL_TIMEx_MasterConfigSynchronization(&htim4, &sMasterConfig);

  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_3);

  HAL_TIM_MspPostInit(&htim4);
}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();

  /* LD1/L3/L2 LEDs */
  HAL_GPIO_WritePin(GPIOB, LD1_Pin|LD3_Pin|LD2_Pin, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = LD1_Pin|LD3_Pin|LD2_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

  /* Piano-knapper */
  GPIO_InitStruct.Pin = GPIO_PIN_9|GPIO_PIN_11|GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_12|GPIO_PIN_13|GPIO_PIN_14|GPIO_PIN_15;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = GPIO_PIN_14;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);

  /* PB8 = TIM4_CH3 (PWM-utgang) */
  GPIO_InitStruct.Pin       = GPIO_PIN_8;
  GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull      = GPIO_NOPULL;
  GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_LOW;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM4;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
}

/**
  * @brief  Error Handler
  */
void Error_Handler(void)
{
  __disable_irq();
  while (1) {}
}