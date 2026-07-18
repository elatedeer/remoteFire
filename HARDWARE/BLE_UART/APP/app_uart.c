/********************************** (C) COPYRIGHT *******************************
 * File Name          : app_uart.c
 * Description        : BLE UART plus DEERCH binding/auth/control protocol.
 *******************************************************************************/

#include "CONFIG.h"
#include <string.h>
#include "HAL.h"
#include "devinfoservice.h"
#include "gattprofile.h"
#include "peripheral.h"
#include "app_uart.h"

#define APP_UART_TX_BUFFER_LENGTH    512U
#define APP_UART_RX_BUFFER_LENGTH    2048U

#define DEER_BOND_MAGIC              0x44455252UL
#define DEER_BOND_FLASH_ADDR         (0x00077C00 - FLASH_ROM_MAX_SIZE)
#define DEER_BOND_FLASH_SIZE         256
#define DEER_PAIR_HEAD               0xD6
#define DEER_PAIR_TAIL               0x6D
#define DEER_PAIR_LEN                11
#define DEER_CMD_PAIR_REQ            0x01
#define DEER_CMD_AUTH_REQ            0x02
#define DEER_CMD_PAIR_OK             0x81
#define DEER_CMD_AUTH_OK             0x82
#define DEER_CTRL_HEAD               0xA5
#define DEER_CTRL_TAIL               0x5A
#define DEER_CTRL_LEN                6
#define DEER_CMD_FIRE_START          0x10
#define DEER_CMD_FIRE_HOLD           0x11
#define DEER_CMD_FIRE_STOP           0x12
#define DEER_ACK_ACCEPT              0x90
#define DEER_ACK_DONE                0x91
#define DEER_ACK_FAIL                0x92
#define DEER_FIRE_HOLD_TIMEOUT_MS    300

#define RX_FIRE1_PIN                 GPIO_Pin_12
#define RX_FIRE2_PIN                 GPIO_Pin_13

typedef struct
{
    uint32_t magic;
    uint32_t remoteId;
    uint32_t bindKey;
    uint8_t paired;
    uint8_t reserved[3];
} deerRxBondStore_t;

uint8_t to_test_buffer[BLE_BUFF_MAX_LEN - 4 - 3];

app_drv_fifo_t app_uart_tx_fifo;
app_drv_fifo_t app_uart_rx_fifo;
bool uart_rx_flag = false;
uint8_t for_uart_rx_black_hole = 0;
uint32_t uart_to_ble_send_evt_cnt = 0;

static uint8_t app_uart_tx_buffer[APP_UART_TX_BUFFER_LENGTH] = {0};
static uint8_t app_uart_rx_buffer[APP_UART_RX_BUFFER_LENGTH] = {0};
static deerRxBondStore_t deerBondStore;
static uint8_t deerBondLoaded;
static uint8_t deerPairingMode;
static uint8_t deerAuthorized;
static uint16_t deerConnHandle = GAP_CONNHANDLE_INIT;
static uint8_t deerFireActive;
static uint8_t deerFireChannel;
static uint8_t deerFireSeq;

static void deerLoadBond(void);
static void deerSaveBond(void);
static uint32_t deerGetLe32(const uint8_t *p);
static void deerPutLe32(uint8_t *p, uint32_t v);
static uint8_t deerSendResponse(uint16_t connHandle, uint8_t cmd);
static uint8_t deerSendCtrlAck(uint16_t connHandle, uint8_t ack, uint8_t channel, uint8_t status, uint8_t seq);
static uint8_t deerHandleBleData(uint16_t connHandle, uint8_t *data, uint16_t length);
static void deerFireSet(uint8_t channel, uint8_t on);
static void deerFireAllOff(void);

void app_uart_process(void)
{
    UINT32 irq_status;
    SYS_DisableAllIrq(&irq_status);
    if(uart_rx_flag)
    {
        tmos_start_task(Peripheral_TaskID, UART_TO_BLE_SEND_EVT, 2);
        uart_rx_flag = false;
    }
    SYS_RecoverIrq(irq_status);

    if(R8_UART3_TFC < UART_FIFO_SIZE)
    {
        app_drv_fifo_read_to_same_addr(&app_uart_tx_fifo, (uint8_t *)&R8_UART3_THR, UART_FIFO_SIZE - R8_UART3_TFC);
    }
}

void app_uart_init()
{
    app_drv_fifo_init(&app_uart_tx_fifo, app_uart_tx_buffer, APP_UART_TX_BUFFER_LENGTH);
    app_drv_fifo_init(&app_uart_rx_fifo, app_uart_rx_buffer, APP_UART_RX_BUFFER_LENGTH);

    deerFireAllOff();
    GPIOA_ModeCfg(RX_FIRE1_PIN | RX_FIRE2_PIN, GPIO_ModeOut_PP_5mA);

    GPIOA_SetBits(bTXD3);
    GPIOA_ModeCfg(bTXD3, GPIO_ModeOut_PP_5mA);
    GPIOA_SetBits(bRXD3);
    GPIOA_ModeCfg(bRXD3, GPIO_ModeIN_PU);

    UART3_DefInit();
    UART3_INTCfg(ENABLE, RB_IER_RECV_RDY | RB_IER_LINE_STAT);
    PFIC_EnableIRQ(UART3_IRQn);

    deerLoadBond();
}

void app_uart_tx_data(uint8_t *data, uint16_t length)
{
    uint16_t write_length = length;
    app_drv_fifo_write(&app_uart_tx_fifo, data, &write_length);
}

__INTERRUPT
__HIGH_CODE
void UART3_IRQHandler(void)
{
    uint16_t error;
    switch(UART3_GetITFlag())
    {
        case UART_II_LINE_STAT:
            UART3_GetLinSTA();
            break;

        case UART_II_RECV_RDY:
        case UART_II_RECV_TOUT:
            error = app_drv_fifo_write_from_same_addr(&app_uart_rx_fifo, (uint8_t *)&R8_UART3_RBR, R8_UART3_RFC);
            if(error != APP_DRV_FIFO_RESULT_SUCCESS)
            {
                uint8_t i;
                for(i = 0; i < R8_UART3_RFC; i++)
                {
                    for_uart_rx_black_hole = R8_UART3_RBR;
                }
            }
            uart_rx_flag = true;
            break;

        case UART_II_THR_EMPTY:
        case UART_II_MODEM_CHG:
        default:
            break;
    }
}

void on_bleuartServiceEvt(uint16_t connection_handle, ble_uart_evt_t *p_evt)
{
    switch(p_evt->type)
    {
        case BLE_UART_EVT_TX_NOTI_DISABLED:
            PRINT("%02x:bleuart_EVT_TX_NOTI_DISABLED\r\n", connection_handle);
            break;

        case BLE_UART_EVT_TX_NOTI_ENABLED:
            PRINT("%02x:bleuart_EVT_TX_NOTI_ENABLED\r\n", connection_handle);
            break;

        case BLE_UART_EVT_BLE_DATA_RECIEVED:
            PRINT("BLE RX DATA len:%d\r\n", p_evt->data.length);
            if(deerHandleBleData(connection_handle, (uint8_t *)p_evt->data.p_data, p_evt->data.length))
            {
                break;
            }

            if(deerAuthorized)
            {
                app_uart_tx_data((uint8_t *)p_evt->data.p_data, p_evt->data.length);
            }
            else
            {
                PRINT("DEER drop unauth data\r\n");
            }
            break;

        default:
            break;
    }
}

void app_uart_deer_start_pairing(void)
{
    deerLoadBond();
    deerPairingMode = TRUE;
    deerAuthorized = FALSE;
    tmos_stop_task(Peripheral_TaskID, SBP_PAIR_TIMEOUT_EVT);
    tmos_start_task(Peripheral_TaskID, SBP_PAIR_TIMEOUT_EVT, MS1_TO_SYSTEM_TIME(30000));
    PRINT("DEER receiver pairing window open, paired %d\r\n", deerBondStore.paired);
}

void app_uart_deer_stop_pairing(void)
{
    deerPairingMode = FALSE;
    PRINT("DEER receiver pairing window closed\r\n");
}

void app_uart_deer_connection_opened(uint16_t connection_handle)
{
    deerConnHandle = connection_handle;
    deerAuthorized = FALSE;
    PRINT("DEER receiver conn opened %x, paired %d\r\n", connection_handle, deerBondStore.paired);
}

void app_uart_deer_connection_closed(uint16_t connection_handle)
{
    if(deerConnHandle == connection_handle)
    {
        deerConnHandle = GAP_CONNHANDLE_INIT;
        deerAuthorized = FALSE;
        deerFireAllOff();
        PRINT("DEER receiver conn closed %x\r\n", connection_handle);
    }
}

uint8_t app_uart_deer_is_authorized(void)
{
    return deerAuthorized;
}

uint8_t app_uart_deer_has_bond(void)
{
    deerLoadBond();
    return deerBondStore.paired;
}

uint8_t app_uart_deer_pairing_active(void)
{
    return deerPairingMode;
}

void app_uart_deer_fire_timeout(void)
{
    if(deerFireActive)
    {
        uint8_t channel = deerFireChannel;
        uint8_t seq = deerFireSeq;
        deerFireAllOff();
        if(deerConnHandle != GAP_CONNHANDLE_INIT)
        {
            deerSendCtrlAck(deerConnHandle, DEER_ACK_FAIL, channel, 0, seq);
        }
    }
}

void app_uart_deer_clear_bond(void)
{
    deerLoadBond();
    deerFireAllOff();
    memset(&deerBondStore, 0, sizeof(deerBondStore));
    deerBondStore.magic = DEER_BOND_MAGIC;
    deerSaveBond();
    deerAuthorized = FALSE;
    deerPairingMode = TRUE;
    tmos_start_task(Peripheral_TaskID, SBP_PAIR_TIMEOUT_EVT, MS1_TO_SYSTEM_TIME(30000));
    PRINT("DEER receiver bond cleared\r\n");
}

static void deerLoadBond(void)
{
    if(deerBondLoaded)
    {
        return;
    }

    EEPROM_READ(DEER_BOND_FLASH_ADDR, (uint32_t *)&deerBondStore, sizeof(deerBondStore));
    if(deerBondStore.magic != DEER_BOND_MAGIC)
    {
        memset(&deerBondStore, 0, sizeof(deerBondStore));
        deerBondStore.magic = DEER_BOND_MAGIC;
        deerSaveBond();
        PRINT("DEER receiver bond init empty\r\n");
    }
    else
    {
        PRINT("DEER receiver bond load paired %d remote %08lx key %08lx\r\n",
              deerBondStore.paired,
              deerBondStore.remoteId,
              deerBondStore.bindKey);
    }
    deerBondLoaded = TRUE;
}

static void deerSaveBond(void)
{
    EEPROM_ERASE(DEER_BOND_FLASH_ADDR, DEER_BOND_FLASH_SIZE);
    EEPROM_WRITE(DEER_BOND_FLASH_ADDR, (uint32_t *)&deerBondStore, sizeof(deerBondStore));
    PRINT("DEER receiver bond save paired %d remote %08lx key %08lx\r\n",
          deerBondStore.paired,
          deerBondStore.remoteId,
          deerBondStore.bindKey);
}

static uint32_t deerGetLe32(const uint8_t *p)
{
    return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void deerPutLe32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint8_t deerSendResponse(uint16_t connHandle, uint8_t cmd)
{
    attHandleValueNoti_t noti;
    uint8_t result;

    if(!ble_uart_notify_is_ready(connHandle))
    {
        return FALSE;
    }

    noti.len = DEER_PAIR_LEN;
    noti.pValue = GATT_bm_alloc(connHandle, ATT_HANDLE_VALUE_NOTI, noti.len, NULL, 0);
    if(noti.pValue == NULL)
    {
        return FALSE;
    }

    noti.pValue[0] = DEER_PAIR_HEAD;
    noti.pValue[1] = cmd;
    deerPutLe32(&noti.pValue[2], deerBondStore.remoteId);
    deerPutLe32(&noti.pValue[6], deerBondStore.bindKey);
    noti.pValue[10] = DEER_PAIR_TAIL;

    result = ble_uart_notify(connHandle, &noti, 0);
    if(result != SUCCESS)
    {
        PRINT("DEER receiver response send fail cmd %02x conn %x\r\n", cmd, connHandle);
        GATT_bm_free((gattMsg_t *)&noti, ATT_HANDLE_VALUE_NOTI);
        return FALSE;
    }
    PRINT("DEER receiver response sent cmd %02x conn %x\r\n", cmd, connHandle);
    return TRUE;
}

static uint8_t deerSendCtrlAck(uint16_t connHandle, uint8_t ack, uint8_t channel, uint8_t status, uint8_t seq)
{
    attHandleValueNoti_t noti;
    uint8_t result;

    if(!ble_uart_notify_is_ready(connHandle))
    {
        return FALSE;
    }

    noti.len = DEER_CTRL_LEN;
    noti.pValue = GATT_bm_alloc(connHandle, ATT_HANDLE_VALUE_NOTI, noti.len, NULL, 0);
    if(noti.pValue == NULL)
    {
        return FALSE;
    }

    noti.pValue[0] = DEER_CTRL_HEAD;
    noti.pValue[1] = ack;
    noti.pValue[2] = channel;
    noti.pValue[3] = status;
    noti.pValue[4] = seq;
    noti.pValue[5] = DEER_CTRL_TAIL;

    result = ble_uart_notify(connHandle, &noti, 0);
    if(result != SUCCESS)
    {
        PRINT("DEER receiver ack send fail ack %02x conn %x\r\n", ack, connHandle);
        GATT_bm_free((gattMsg_t *)&noti, ATT_HANDLE_VALUE_NOTI);
        return FALSE;
    }
    PRINT("DEER receiver ack sent ack %02x ch %d seq %d conn %x\r\n", ack, channel, seq, connHandle);
    return TRUE;
}

static void deerFireSet(uint8_t channel, uint8_t on)
{
    uint32_t pin = (channel == 1) ? RX_FIRE1_PIN : RX_FIRE2_PIN;
    if(on)
    {
        GPIOA_SetBits(pin);
        app_uart_deer_set_fire_led(TRUE);
    }
    else
    {
        GPIOA_ResetBits(pin);
        if(!deerFireActive)
        {
            app_uart_deer_set_fire_led(FALSE);
        }
    }
}

static void deerFireAllOff(void)
{
    GPIOA_ResetBits(RX_FIRE1_PIN | RX_FIRE2_PIN);
    deerFireActive = FALSE;
    deerFireChannel = 0;
    app_uart_deer_set_fire_led(FALSE);
}

static uint8_t deerHandleBleData(uint16_t connHandle, uint8_t *data, uint16_t length)
{
    uint32_t remoteId;
    uint32_t bindKey;

    deerLoadBond();
    PRINT("DEER receiver got ble data len %d conn %x head %02x cmd %02x tail %02x pairing %d auth %d\r\n",
          length,
          connHandle,
          (length > 0) ? data[0] : 0,
          (length > 1) ? data[1] : 0,
          (length > 10) ? data[10] : 0,
          deerPairingMode,
          deerAuthorized);

    if(length == DEER_PAIR_LEN && data[0] == DEER_PAIR_HEAD && data[10] == DEER_PAIR_TAIL)
    {
        remoteId = deerGetLe32(&data[2]);
        bindKey = deerGetLe32(&data[6]);

        if(data[1] == DEER_CMD_PAIR_REQ)
        {
            if(deerPairingMode)
            {
                deerBondStore.remoteId = remoteId;
                deerBondStore.bindKey = bindKey;
                deerBondStore.paired = TRUE;
                deerSaveBond();
                deerAuthorized = TRUE;
                deerPairingMode = FALSE;
                tmos_stop_task(Peripheral_TaskID, SBP_PAIR_TIMEOUT_EVT);
                deerSendResponse(connHandle, DEER_CMD_PAIR_OK);
                app_uart_deer_set_pair_led(TRUE);
                app_uart_deer_set_conn_led(TRUE);
                PRINT("DEER pair ok\r\n");
            }
            else
            {
                PRINT("DEER pair ignored\r\n");
            }
            return TRUE;
        }

        if(data[1] == DEER_CMD_AUTH_REQ)
        {
            if(deerBondStore.paired &&
               deerBondStore.remoteId == remoteId &&
               deerBondStore.bindKey == bindKey)
            {
                deerAuthorized = TRUE;
                deerSendResponse(connHandle, DEER_CMD_AUTH_OK);
                app_uart_deer_set_conn_led(TRUE);
                PRINT("DEER auth ok\r\n");
            }
            else
            {
                deerAuthorized = FALSE;
                PRINT("DEER auth fail paired %d rxRemote %08lx rxKey %08lx gotRemote %08lx gotKey %08lx\r\n",
                      deerBondStore.paired,
                      deerBondStore.remoteId,
                      deerBondStore.bindKey,
                      remoteId,
                      bindKey);
            }
            return TRUE;
        }
    }

    if(length == DEER_CTRL_LEN && data[0] == DEER_CTRL_HEAD && data[5] == DEER_CTRL_TAIL)
    {
        if(deerAuthorized)
        {
            uint8_t cmd = data[1];
            uint8_t channel = data[2];
            uint8_t seq = data[4];

            if(channel != 1 && channel != 2)
            {
                deerSendCtrlAck(connHandle, DEER_ACK_FAIL, channel, 0, seq);
                return TRUE;
            }

            if(cmd == DEER_CMD_FIRE_START)
            {
                deerFireAllOff();
                deerFireSet(channel, TRUE);
                deerFireActive = TRUE;
                deerFireChannel = channel;
                deerFireSeq = seq;
                tmos_start_task(Peripheral_TaskID, SBP_FIRE_HOLD_EVT, MS1_TO_SYSTEM_TIME(DEER_FIRE_HOLD_TIMEOUT_MS));
                deerSendCtrlAck(connHandle, DEER_ACK_ACCEPT, channel, 1, seq);
                PRINT("DEER fire start ch %d seq %d\r\n", channel, seq);
            }
            else if(cmd == DEER_CMD_FIRE_HOLD)
            {
                if(deerFireActive && deerFireChannel == channel)
                {
                    deerFireSet(channel, TRUE);
                    deerFireSeq = seq;
                    tmos_start_task(Peripheral_TaskID, SBP_FIRE_HOLD_EVT, MS1_TO_SYSTEM_TIME(DEER_FIRE_HOLD_TIMEOUT_MS));
                }
                else
                {
                    deerSendCtrlAck(connHandle, DEER_ACK_FAIL, channel, 0, seq);
                }
            }
            else if(cmd == DEER_CMD_FIRE_STOP)
            {
                if(deerFireActive && deerFireChannel == channel)
                {
                    deerFireAllOff();
                    tmos_stop_task(Peripheral_TaskID, SBP_FIRE_HOLD_EVT);
                    deerSendCtrlAck(connHandle, DEER_ACK_DONE, channel, 1, seq);
                    PRINT("DEER fire stop ch %d seq %d\r\n", channel, seq);
                }
                else
                {
                    deerSendCtrlAck(connHandle, DEER_ACK_DONE, channel, 0, seq);
                }
            }
            else
            {
                deerSendCtrlAck(connHandle, DEER_ACK_FAIL, channel, 0, seq);
            }
        }
        else
        {
            PRINT("DEER ctrl drop unauth\r\n");
        }
        return TRUE;
    }

    return FALSE;
}

/*********************************************************************
*********************************************************************/

