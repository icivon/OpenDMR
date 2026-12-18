/* Decode the actual DM-36 driver's GPIO writes, including the ACK clocks. */
#include <assert.h>
#include <string.h>
#include "rda5807.c"

static bool scl = true, sda = true, released, active;
static unsigned bits, count, nack, delay;
static uint8_t bytes[16], word;

void delay_us(uint32_t us) { (void)us; }
void delay_ms(uint32_t ms) { delay += ms; }

uint32_t gpio_ext_stub(uint32_t pin)
{
    assert(pin == PIN_SDIO && scl && released);
    return count == nack ? GPIO_BIT(pin) : 0;
}

void gpio_input(uint32_t pin)
{
    assert(pin == PIN_SDIO);
    released = true;
}

void gpio_output(uint32_t pin, bool level)
{
    if (pin == PIN_SDIO) {
        if (scl && sda != level) {
            active = !level;
            bits = 0;
        }
        sda = level;
        released = false;
        return;
    }
    assert(pin == PIN_SCLK);
    if (active && !scl && level) {
        if (bits == 8) {
            assert(released && count < sizeof(bytes));
            bytes[count++] = word;
            bits = 0;
        } else {
            assert(!released);
            word = (uint8_t)((word << 1) | sda);
            bits++;
        }
    }
    scl = level;
}

static void expect(const uint8_t *data, unsigned n)
{
    assert(!active && scl && sda);
    assert(count == n && !memcmp(bytes, data, n));
    count = 0;
}

int main(void)
{
    const uint8_t reset[] = {0x20, 0, 2};
    const uint8_t on[] = {0x20, 0xC0, 0x0D};
    const uint8_t tune[] = {0x20, 0xC0, 0x0D, 0x20, 0x50};
    const uint8_t vol[] = {0x20, 0xC0, 0x0D, 0x20, 0x40, 0x0E, 0, 0x88, 0x8F};

    assert(rda5807_write(2, 2));
    expect(reset, sizeof(reset));
    assert(delay == 1);
    assert(rda5807_write(2, 0xC00D));
    expect(on, sizeof(on));
    assert(delay == 1);
    assert(rda5807_write(3, 0x2050));
    expect(tune, sizeof(tune));
    assert(rda5807_write(5, 0x888F));
    expect(vol, sizeof(vol));
    nack = 4;
    assert(!rda5807_write(3, 0x2110));
    expect((const uint8_t[]){0x20, 0xC0, 0x0D, 0x21}, 4);
    nack = 1;
    assert(!rda5807_write(2, 2));
    expect(reset, 1);
    nack = 0;
    assert(rda5807_write(5, 0x888F));
    expect(vol, sizeof(vol));
    assert(!rda5807_write(6, 0) && count == 0);
    return 0;
}
