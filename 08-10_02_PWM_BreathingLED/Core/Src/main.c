/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "tim.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
volatile uint8_t  key_flag = 0;      /* 中断置 1，主循环取走 */
volatile uint32_t ms_tick  = 0;      /* TIM6 每 1 ms 加一 */

uint8_t  led_mode    = 0;            /* 0=常亮 1=闪烁 2=呼吸 */
uint16_t ccr_now     = 800;          /* 当前比较值 */
uint8_t  breath_dir  = 1;            /* 0=变亮 1=变暗 */
uint32_t last_blink  = 0;
uint32_t last_breath = 0;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
#define CCR_MAX       800U
#define CCR_STEP      2U        /* 改成 2 就是 4 秒呼吸 */
#define BREATH_MS     5U
#define KEY_CONFIRM   20U      /* 按下确认时间 */
#define KEY_TIMEOUT   100U     /* 确认超时，放弃本次事件 */

/* 短临界区：保证标志的读-改-写不被打断 */
#define ENTER_CRITICAL()   __disable_irq()
#define EXIT_CRITICAL()    __enable_irq()

/* ---- 中断回调：只做最少的事 ---- */

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin == GPIO_PIN_0)
    {
        key_flag = 1U;                 /* 只记录，不消抖、不切模式 */
    }
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6)
    {
        ms_tick++;                     /* 只累加，不做业务 */
    }
}

/* ---- 灯效 ---- */

static void pwm_update(void)
{
    __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, ccr_now);
}

static void mode_set(uint8_t m)
{
    led_mode    = m;
    last_blink  = ms_tick;
    last_breath = ms_tick;

    if (m == 0U)                       /* 常亮 */
    {
        ccr_now = CCR_MAX;
    }
    else if (m == 1U)                  /* 闪烁：从亮开始 */
    {
        ccr_now = CCR_MAX;
    }
    else                               /* 呼吸：从最暗开始变亮 */
    {
        ccr_now    = 0U;
        breath_dir = 0U;
    }
    pwm_update();
}

/* ---- 按键：非阻塞状态机 ---- */

static void key_task(void)
{
    static uint8_t  state = 0U;        /* 0空闲 1按下消抖 2已按下 3释放消抖 */
    static uint32_t t_ref = 0U;

    uint8_t is_low = (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_0) == GPIO_PIN_RESET) ? 1U : 0U;

    switch (state)
    {
    case 0U:                           /* 等中断事件 */
        if (key_flag != 0U)
        {
            ENTER_CRITICAL();
            key_flag = 0U;
            EXIT_CRITICAL();

            t_ref = ms_tick;
            state = 1U;
        }
        break;

    case 1U:                           /* 连续 20 ms 低电平才确认 */
        if (is_low != 0U)
        {
            if ((uint32_t)(ms_tick - t_ref) >= KEY_CONFIRM)
            {
                state = 2U;
                mode_set((uint8_t)((led_mode + 1U) % 3U));
            }
        }
        else if ((uint32_t)(ms_tick - t_ref) >= KEY_TIMEOUT)
        {
            state = 0U;                /* 超时还没稳定，丢掉 */
        }
        break;

    case 2U:                           /* 已按下，等松手 */
        if (is_low == 0U)
        {
            t_ref = ms_tick;
            state = 3U;
        }
        break;

    case 3U:                           /* 连续 20 ms 高电平才允许下一次 */
        if (is_low != 0U)
        {
            state = 2U;                /* 又按下去了 */
        }
        else if ((uint32_t)(ms_tick - t_ref) >= KEY_CONFIRM)
        {
            state = 0U;
        }
        break;

    default:
        state = 0U;
        break;
    }
}

/* ---- 灯效推进 ---- */

static void led_task(void)
{
    switch (led_mode)
    {
    case 0U:                           /* 常亮 */
        if (ccr_now != CCR_MAX)
        {
            ccr_now = CCR_MAX;
            pwm_update();
        }
        break;

    case 1U:                           /* 闪烁：每 500 ms 翻转 */
        if ((uint32_t)(ms_tick - last_blink) >= 500U)
        {
            last_blink = ms_tick;
            ccr_now = (ccr_now == 0U) ? CCR_MAX : 0U;
            pwm_update();
        }
        break;

    case 2U:                           /* 呼吸：每 5 ms 走一步 */
        if ((uint32_t)(ms_tick - last_breath) >= BREATH_MS)
        {
            last_breath = ms_tick;

            if (breath_dir == 0U)                       /* 变亮 */
            {
                if ((uint16_t)(ccr_now + CCR_STEP) >= CCR_MAX)
                {
                    ccr_now    = CCR_MAX;
                    breath_dir = 1U;
                }
                else
                {
                    ccr_now = (uint16_t)(ccr_now + CCR_STEP);
                }
            }
            else                                        /* 变暗 */
            {
                if (ccr_now <= CCR_STEP)
                {
                    ccr_now    = 0U;
                    breath_dir = 0U;
                }
                else
                {
                    ccr_now = (uint16_t)(ccr_now - CCR_STEP);
                }
            }
            pwm_update();
        }
        break;

    default:
        break;
    }
}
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
  MX_GPIO_Init();
  MX_TIM6_Init();
  MX_TIM10_Init();
  /* USER CODE BEGIN 2 */
 HAL_TIM_Base_Start_IT(&htim6);              /* 启动 1 ms 节拍 */
 HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1);  /* 启动 PWM 输出 */
 mode_set(0U); 
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
		key_task();
		led_task();
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 8;
  RCC_OscInitStruct.PLL.PLLN = 168;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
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
