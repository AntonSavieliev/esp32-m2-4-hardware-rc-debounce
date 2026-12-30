// Порівняння 4 методів debounce на зовнішній кнопці (з RC-фільтром і без)

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "hardware-rc";

#define LED_GPIO GPIO_NUM_14 // Світлодіод
#define BTN_GPIO GPIO_NUM_4	 // Зовнішня кнопка
#define POLL_MS 10			 // Період опитування
#define TIME_DEBOUNCE_MS 50	 // Для time-based
#define STATE_DEBOUNCE_MS 40 // Для state-based і polling

// Стани кнопки для polling
typedef enum
{
	BTN_RELEASED,
	BTN_PRESS_WAIT,
	BTN_PRESSED,
	BTN_RELEASE_WAIT,
} btn_state_t;

static volatile uint32_t irq_count = 0;
static volatile bool time_pending = false;
static volatile bool state_pending = false;

static uint32_t time_count = 0;
static uint32_t state_count = 0;
static uint32_t poll_count = 0;
static bool led_on = false;

// Обробник апаратного переривання (ISR) від кнопки
static void IRAM_ATTR gpio_isr_handler(void *arg)
{
	(void)arg;
	irq_count = irq_count + 1;
	time_pending = true;
	state_pending = true;
}

// Ініціалізація виводу світлодіода
static void setup_led(void)
{
	gpio_reset_pin(LED_GPIO);
	gpio_set_direction(LED_GPIO, GPIO_MODE_OUTPUT);
	gpio_set_level(LED_GPIO, 0);
}

// Налаштування піна кнопки (підтяжка зовнішня, 10k)
static void setup_button_irq(void)
{
	gpio_config_t io = {
		.pin_bit_mask = 1ULL << BTN_GPIO,
		.mode = GPIO_MODE_INPUT,
		.pull_up_en = GPIO_PULLUP_DISABLE,
		.pull_down_en = GPIO_PULLDOWN_DISABLE,
		.intr_type = GPIO_INTR_NEGEDGE,
	};
	ESP_ERROR_CHECK(gpio_config(&io));
	ESP_ERROR_CHECK(gpio_install_isr_service(ESP_INTR_FLAG_IRAM));
	ESP_ERROR_CHECK(gpio_isr_handler_add(BTN_GPIO, gpio_isr_handler, NULL));
}

// Частина 2: time-based
static void time_based_process(int64_t now_ms)
{
	static int64_t last_press_ms = 0;

	if (!time_pending)
	{
		return;
	}
	time_pending = false;

	if ((now_ms - last_press_ms) < TIME_DEBOUNCE_MS)
	{
		return;
	}
	if (gpio_get_level(BTN_GPIO) != 0)
	{
		return;
	}
	last_press_ms = now_ms;
	time_count++;
}

// Частина 3: state-based
static void state_based_process(int64_t now_ms)
{
	static bool waiting = false;
	static int64_t start_ms = 0;

	if (!state_pending)
	{
		return;
	}
	if (!waiting)
	{
		waiting = true;
		start_ms = now_ms;
		return;
	}
	if ((now_ms - start_ms) < STATE_DEBOUNCE_MS)
	{
		return;
	}
	waiting = false;
	state_pending = false;

	if (gpio_get_level(BTN_GPIO) == 0)
	{
		state_count++;
	}
}

// Вивід усіх лічильників
static void log_counts(void)
{
	ESP_LOGI(TAG, "no-debounce=%lu  time=%lu  state=%lu  polling=%lu",
			 (unsigned long)irq_count,
			 (unsigned long)time_count,
			 (unsigned long)state_count,
			 (unsigned long)poll_count);
}

// Частина 4: polling (машина станів)
static void polling_process(int64_t now_ms)
{
	static btn_state_t btn_state = BTN_RELEASED;
	static int64_t start_ms = 0;
	bool pressed = (gpio_get_level(BTN_GPIO) == 0);

	switch (btn_state)
	{
	case BTN_RELEASED:
		if (pressed)
		{
			start_ms = now_ms;
			btn_state = BTN_PRESS_WAIT;
		}
		break;

	case BTN_PRESS_WAIT:
		if (!pressed)
		{
			btn_state = BTN_RELEASED;
		}
		else if ((now_ms - start_ms) >= STATE_DEBOUNCE_MS)
		{
			btn_state = BTN_PRESSED;
			poll_count++;
			led_on = !led_on;
			gpio_set_level(LED_GPIO, led_on ? 1 : 0);
		}
		break;

	case BTN_PRESSED:
		if (!pressed)
		{
			start_ms = now_ms;
			btn_state = BTN_RELEASE_WAIT;
		}
		break;

	case BTN_RELEASE_WAIT:
		if (pressed)
		{
			btn_state = BTN_PRESSED;
		}
		else if ((now_ms - start_ms) >= STATE_DEBOUNCE_MS)
		{
			btn_state = BTN_RELEASED;
			log_counts();
		}
		break;
	}
}

// Головна точка входу в програму

void app_main(void)
{
	setup_led();
	setup_button_irq();

	ESP_LOGI(TAG, "ready: BTN%d -> LED%d", (int)BTN_GPIO, (int)LED_GPIO);

	while (1)
	{
		int64_t now_ms = esp_timer_get_time() / 1000;

		time_based_process(now_ms);
		state_based_process(now_ms);
		polling_process(now_ms);
		vTaskDelay(pdMS_TO_TICKS(POLL_MS));
	}
}