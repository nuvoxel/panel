// See can.h. Straight to the registers (RM0008 chapter 24).
#include "can.h"
#include "bay.h"
#include "shelf_proto.h"

#define RING 64
static volatile CanFrame s_ring[RING];
static volatile uint8_t s_in, s_out;

extern "C" void USB_LP_CAN1_RX0_IRQHandler(void)
{
    while (CAN1->RF0R & CAN_RF0R_FMP0) {
        uint32_t ir = CAN1->sFIFOMailBox[0].RIR, lo = CAN1->sFIFOMailBox[0].RDLR, hi = CAN1->sFIFOMailBox[0].RDHR;
        uint8_t next = (s_in + 1) % RING;
        if (next != s_out && !(ir & CAN_RI0R_RTR)) {
            volatile CanFrame *f = &s_ring[s_in];
            f->ext = ir & CAN_RI0R_IDE;
            f->id = f->ext ? ir >> 3 : ir >> 21;
            f->len = CAN1->sFIFOMailBox[0].RDTR & 15;
            if (f->len > 8) f->len = 8;
            f->picked = !(GPIOB->IDR & GPIO_PIN_14);      // PIN_ID_IN, now: by the time it is looked at another board's turn may have come
            for (int i = 0; i < 4; i++) { f->d[i] = lo >> (8 * i); f->d[i + 4] = hi >> (8 * i); }
            s_in = next;
        }
        CAN1->RF0R = CAN_RF0R_RFOM0;
        while (CAN1->RF0R & CAN_RF0R_RFOM0) {}
    }
}

void can_begin()
{
    __HAL_RCC_CAN1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef g = {};
    g.Pin = GPIO_PIN_12; g.Mode = GPIO_MODE_AF_PP; g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_11; g.Mode = GPIO_MODE_INPUT; g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(GPIOA, &g);

    CAN1->MCR = CAN_MCR_INRQ;                                 // out of sleep, into setup
    uint32_t t = millis();
    while (!(CAN1->MSR & CAN_MSR_INAK) && millis() - t < 50) {}
    CAN1->MCR = CAN_MCR_INRQ | CAN_MCR_ABOM | CAN_MCR_TXFP;   // recover by itself; send in order
    // 8 clocks a quantum. 36 MHz: 18 quanta a bit; 32 MHz (no crystal): 16. Sampled at 83 / 81 %.
    uint32_t tq = HAL_RCC_GetPCLK1Freq() / 8 / SP_BITRATE, seg2 = 3, seg1 = tq - 1 - seg2;
    CAN1->BTR = (1u << CAN_BTR_SJW_Pos) | ((seg2 - 1) << CAN_BTR_TS2_Pos) | ((seg1 - 1) << CAN_BTR_TS1_Pos) | (8 - 1);
    // Only what the controller sends: kinds 0x01 and 0x02, for this node or all (checked in main).
    CAN1->FMR |= CAN_FMR_FINIT;
    CAN1->FM1R &= ~1u; CAN1->FS1R |= 1u; CAN1->FFA1R &= ~1u;
    CAN1->sFilterRegister[0].FR1 = 0;                          // identifier under 0x080, 11-bit
    CAN1->sFilterRegister[0].FR2 = (0x780u << 21) | CAN_RI0R_IDE;
    CAN1->FA1R |= 1u;
    CAN1->FMR &= ~CAN_FMR_FINIT;
    CAN1->IER = CAN_IER_FMPIE0;
    HAL_NVIC_SetPriority(USB_LP_CAN1_RX0_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(USB_LP_CAN1_RX0_IRQn);
    CAN1->MCR &= ~CAN_MCR_INRQ;
}

bool can_read(CanFrame *f)
{
    if (s_out == s_in) return false;
    volatile CanFrame *s = &s_ring[s_out];
    f->id = s->id; f->ext = s->ext; f->len = s->len; f->picked = s->picked;
    for (int i = 0; i < 8; i++) f->d[i] = s->d[i];
    s_out = (s_out + 1) % RING;
    return true;
}

static uint32_t s_acked;
bool can_up() { return s_acked && millis() - s_acked < 5000; }

static void note_acks()
{
    uint32_t tsr = CAN1->TSR, done = tsr & (CAN_TSR_RQCP0 | CAN_TSR_RQCP1 | CAN_TSR_RQCP2);
    if (tsr & (CAN_TSR_TXOK0 | CAN_TSR_TXOK1 | CAN_TSR_TXOK2)) s_acked = millis();
    if (done) CAN1->TSR = done;
}

bool can_send(uint32_t id, bool ext, const uint8_t *d, uint8_t len)
{
    uint32_t t = millis();
    note_acks();
    while (!(CAN1->TSR & (CAN_TSR_TME0 | CAN_TSR_TME1 | CAN_TSR_TME2))) {
        if (millis() - t > 30) {                               // nobody answers: do not keep old news
            CAN1->TSR = CAN_TSR_ABRQ0 | CAN_TSR_ABRQ1 | CAN_TSR_ABRQ2;
            return false;
        }
    }
    int m = CAN1->TSR & CAN_TSR_TME0 ? 0 : CAN1->TSR & CAN_TSR_TME1 ? 1 : 2;
    uint32_t w[2] = {0, 0};
    for (int i = 0; i < len; i++) w[i / 4] |= (uint32_t)d[i] << (8 * (i % 4));
    CAN1->sTxMailBox[m].TDTR = len;
    CAN1->sTxMailBox[m].TDLR = w[0];
    CAN1->sTxMailBox[m].TDHR = w[1];
    CAN1->sTxMailBox[m].TIR = (ext ? (id << 3) | CAN_TI0R_IDE : id << 21) | CAN_TI0R_TXRQ;
    return true;
}
