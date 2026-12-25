// Original TTGO T-Display, classic ESP32, Arduino ESP32 core.
// Standalone test. Do not run a second display driver on these pins.
// Serial Monitor 115200. The visible colour bars should stay unchanged.
#include <Arduino.h>
#include <driver/gpio.h>
#include <soc/soc.h>
#include <soc/gpio_reg.h>
#include <initializer_list>
#include <cstring>

class LCD {
  static constexpr int clk=18, sda=19, cs=5, dc=16, rst=23, bl=4;
  static constexpr uint32_t C=1U<<clk, D=1U<<sda;

  static void put(uint8_t v) {
    for (unsigned m=128; m; m>>=1) {
      REG_WRITE(GPIO_OUT_W1TC_REG,C);
      if (v&m) REG_WRITE(GPIO_OUT_W1TS_REG,D);
      else REG_WRITE(GPIO_OUT_W1TC_REG,D);
      REG_WRITE(GPIO_OUT_W1TS_REG,C);
    }
    REG_WRITE(GPIO_OUT_W1TC_REG,C);
  }

  static void word16(uint16_t v) { put(v>>8); put(v); }
  static void cmd(uint8_t v) {
    digitalWrite(dc,LOW);
    put(v);
    digitalWrite(dc,HIGH);
  }

  // Raw GRAM coordinates, including the areas outside the glass.
  static void window(int x,int y,int n) {
    cmd(0x2A); word16(x); word16(x+n-1);
    cmd(0x2B); word16(y); word16(y);
  }

  static void startRead() {
    digitalWrite(dc,LOW);
    for (unsigned m=128; m; m>>=1) {
      if (0x2E&m) REG_WRITE(GPIO_OUT_W1TS_REG,D);
      else REG_WRITE(GPIO_OUT_W1TC_REG,D);
      delayMicroseconds(1);
      REG_WRITE(GPIO_OUT_W1TS_REG,C);
      delayMicroseconds(1);
      // Release SDA before the last falling edge of RAMRD.
      if (m==1) {
        gpio_set_direction(GPIO_NUM_19,GPIO_MODE_INPUT);
        digitalWrite(dc,HIGH);
      }
      REG_WRITE(GPIO_OUT_W1TC_REG,C);
      delayMicroseconds(1);
    }
  }

  static inline uint8_t get8() {
    uint8_t v=0;
    for (int i=0; i<8; ++i) {
      asm volatile("nop; nop; nop; nop; nop; nop; nop; nop;");
      REG_WRITE(GPIO_OUT_W1TS_REG,C);
      asm volatile("nop; nop; nop; nop; nop; nop; nop; nop;");
      v=(v<<1) | ((REG_READ(GPIO_IN_REG)&D)!=0);
      REG_WRITE(GPIO_OUT_W1TC_REG,C);
    }
    return v;
  }

public:
  static void begin() {
    for (int pin : {clk,sda,cs,dc,rst,bl}) pinMode(pin,OUTPUT);
    digitalWrite(bl,LOW);
    digitalWrite(cs,HIGH);
    digitalWrite(clk,LOW);
    gpio_set_direction(GPIO_NUM_19,GPIO_MODE_INPUT_OUTPUT);
    gpio_set_pull_mode(GPIO_NUM_19,GPIO_FLOATING);
    digitalWrite(rst,LOW); delay(30);
    digitalWrite(rst,HIGH); delay(150);
    digitalWrite(cs,LOW);
    cmd(0x11); delay(130);
    cmd(0x3A); put(0x55);
    cmd(0x36); put(0xA0); // Landscape, 320 x 240
    cmd(0x21); cmd(0x13);
    cmd(0x2A); word16(40); word16(279);
    cmd(0x2B); word16(52); word16(186);
    cmd(0x2C);
    for (int y=0; y<135; ++y)
      for (int x=0; x<240; ++x)
        word16(x<80 ? 0xF800 : x<160 ? 0x07E0 : 0x001F);
    cmd(0x29);
    digitalWrite(cs,HIGH); delay(20);
    digitalWrite(bl,HIGH);
  }

  static void writeRow(int x,int y,int n,const uint16_t *src) {
    digitalWrite(cs,LOW);
    window(x,y,n);
    cmd(0x2C);
    for (int i=0; i<n; ++i) word16(src[i]);
    digitalWrite(cs,HIGH);
  }

  // Caller limits each transfer to 16 pixels on a single row.
  static void readRow(int x,int y,int n,uint16_t *dst) {
    static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
    digitalWrite(cs,LOW);
    cmd(0x3A); put(0x66);
    window(x,y,n);
    digitalWrite(cs,HIGH); delayMicroseconds(2);
    digitalWrite(cs,LOW);
    startRead();
    portENTER_CRITICAL(&mux);
    get8(); // Eight dummy clocks
    for (int i=0; i<n; ++i) {
      uint8_t r=get8();
      uint8_t g=get8();
      uint8_t b=get8();
      dst[i]=((r&0xF8)<<8) | ((g&0xFC)<<3) | (b>>3);
    }
    portEXIT_CRITICAL(&mux);
    digitalWrite(cs,HIGH); delayMicroseconds(1);
    gpio_set_direction(GPIO_NUM_19,GPIO_MODE_INPUT_OUTPUT);
    digitalWrite(cs,LOW);
    cmd(0x3A); put(0x55);
    digitalWrite(cs,HIGH);
  }
};

// Single owner. Use push and pop from the same task.
class GramRing {
  uint32_t head=0, tail=0, used=0;

  static void transfer(uint32_t pos,uint8_t *data,uint32_t bytes,bool writing) {
    uint16_t pixels[16];
    while (bytes) {
      uint32_t p=pos/2;
      unsigned x,y,end;
      if (p<16640) {                 // 52 full rows above the glass
        x=p%320; y=p/320; end=320;
      } else if (p<27440) {         // 40 pixels on either side
        p-=16640;
        y=52+p/80; x=p%80;
        if (x<40) end=40;
        else { x+=240; end=320; }
      } else {                      // 53 full rows below the glass
        p-=27440;
        x=p%320; y=187+p/320; end=320;
      }

      unsigned offset=pos&1, n=end-x;
      if (n>16) n=16;
      unsigned take=n*2-offset;
      if (take>bytes) take=bytes;
      n=(offset+take+1)/2;
      // Preserve the other byte of a partially overwritten pixel.
      if (!writing || offset || take!=2*n) LCD::readRow(x,y,n,pixels);
      auto raw=reinterpret_cast<uint8_t*>(pixels);
      if (writing) {
        memcpy(raw+offset,data,take);
        LCD::writeRow(x,y,n,pixels);
      } else memcpy(data,raw+offset,take);
      data+=take; bytes-=take; pos+=take;
      if (pos==capacity) pos=0;
    }
  }

public:
  static constexpr uint32_t capacity=88800;
  uint32_t available() const { return used; }
  uint32_t space() const { return capacity-used; }

  bool push(uint8_t *src,uint32_t n) {
    if (n>space()) return false;
    transfer(head,src,n,true);
    head=(head+n)%capacity;
    used+=n;
    return true;
  }

  bool pop(uint8_t *dst,uint32_t n) {
    if (n>used) return false;
    transfer(tail,dst,n,false);
    tail=(tail+n)%capacity;
    used-=n;
    return true;
  }
};

GramRing ring;
uint8_t block[481]; // Odd length deliberately tests unaligned transfers.

uint8_t pattern(uint32_t i) {
  i^=i>>16;
  i*=0x45D9F3Bu;
  i^=i>>16;
  return uint8_t(i);
}

void setup() {
  Serial.begin(115200);
  LCD::begin();
  Serial.println("Testing 88800 bytes of hidden GRAM");
  uint32_t written=0, checked=0, bad=0;
  const uint32_t total=1920000;
  while (checked<total) {
    // Fill the entire ring first, then refill as space becomes available.
    while (written<total && ring.space()) {
      uint32_t n=sizeof(block);
      if (n>ring.space()) n=ring.space();
      if (n>total-written) n=total-written;
      for (uint32_t j=0; j<n; ++j) block[j]=pattern(written+j);
      if (!ring.push(block,n)) { Serial.println("Push failed"); return; }
      written+=n;
    }
    uint32_t n=417;
    if (n>ring.available()) n=ring.available();
    if (!n || !ring.pop(block,n)) { Serial.println("Pop failed"); return; }
    for (uint32_t j=0; j<n; ++j) {
      uint8_t expected=pattern(checked+j);
      if (block[j]!=expected && ++bad<=5)
        Serial.printf("Byte %u wanted %02X got %02X\n",
                      unsigned(checked+j),unsigned(expected),unsigned(block[j]));
    }
    checked+=n;
    if ((checked/417)%32==0) delay(1);
  }
  Serial.printf("Checked %u bytes, wraps %u, bad bytes %u\n",
                unsigned(checked),unsigned(checked/GramRing::capacity),unsigned(bad));
  Serial.println(bad ? "FAIL" : "PASS");
}

void loop() { delay(1000); }
