/********************************** (C) COPYRIGHT *******************************
 * File Name          : multiCentral.c
 * Description        : DEERCH remote controller demo based on MultiCentral.
 *******************************************************************************/

#include "CONFIG.h"
#include <string.h>
#include "HAL.h"
#include "gattprofile.h"
#include "multiCentral.h"

#define DEFAULT_MAX_SCAN_RES                10
#define DEFAULT_SCAN_DURATION               2400
#define DEFAULT_MIN_CONNECTION_INTERVAL     8
#define DEFAULT_MAX_CONNECTION_INTERVAL     24
#define DEFAULT_CONNECTION_TIMEOUT          200
#define DEFAULT_DISCOVERY_MODE              DEVDISC_MODE_ALL
#define DEFAULT_DISCOVERY_ACTIVE_SCAN       TRUE
#define DEFAULT_DISCOVERY_WHITE_LIST        FALSE
#define DEFAULT_LINK_HIGH_DUTY_CYCLE        FALSE
#define DEFAULT_LINK_WHITE_LIST             FALSE
#define DEFAULT_RSSI_PERIOD                 2400
#define DEFAULT_UPDATE_MIN_CONN_INTERVAL    8
#define DEFAULT_UPDATE_MAX_CONN_INTERVAL    24
#define DEFAULT_UPDATE_SLAVE_LATENCY        0
#define DEFAULT_UPDATE_CONN_TIMEOUT         200
#define DEFAULT_PASSCODE                    0
#define DEFAULT_PAIRING_MODE                GAPBOND_PAIRING_MODE_WAIT_FOR_REQ
#define DEFAULT_MITM_MODE                   FALSE
#define DEFAULT_BONDING_MODE                FALSE
#define DEFAULT_IO_CAPABILITIES             GAPBOND_IO_CAP_NO_INPUT_NO_OUTPUT
#define DEFAULT_SVC_DISCOVERY_DELAY         160
#define DEFAULT_PARAM_UPDATE_DELAY          800
#define DEFAULT_CONTROL_DELAY               80
#define DEFAULT_WRITE_CCCD_DELAY            80
#define ESTABLISH_LINK_TIMEOUT              3200
#define CHAR_DESC_HDL_UUID16_LEN            7

#define DEER_NAME_PREFIX                    "DEERCH"
#define DEER_NAME_PREFIX_LEN                6
#define DEER_BOND_MAGIC                     0x44455243UL
#define DEER_BOND_FLASH_ADDR                (0x00077C00 - FLASH_ROM_MAX_SIZE)
#define DEER_BOND_FLASH_SIZE                256
#define DEER_LONG_PRESS_TICKS               20
#define DEER_PAIR_WINDOW_MS                 30000
#define DEER_KEY_POLL_MS                    100

#define DEER_PAIR_HEAD                      0xD6
#define DEER_PAIR_TAIL                      0x6D
#define DEER_PAIR_LEN                       11
#define DEER_CMD_PAIR_REQ                   0x01
#define DEER_CMD_AUTH_REQ                   0x02
#define DEER_CMD_PAIR_OK                    0x81
#define DEER_CMD_AUTH_OK                    0x82
#define DEER_CTRL_HEAD                      0xA5
#define DEER_CTRL_TAIL                      0x5A
#define DEER_CTRL_LEN                       6
#define DEER_CMD_FIRE_START                 0x10
#define DEER_CMD_FIRE_HOLD                  0x11
#define DEER_CMD_FIRE_STOP                  0x12
#define DEER_ACK_ACCEPT                     0x90
#define DEER_ACK_DONE                       0x91
#define DEER_ACK_FAIL                       0x92
#define DEER_TARGET_ALL                     0xFF

#define DEER_FIRE_ARM_TICKS                 20
#define DEER_FIRE_CONFIRM_TICKS             50
#define DEER_LED_PERIOD_MS                  100
#define DEER_SELF_TEST_HALF_TICKS           10

#define RC_KEY1_PIN                         GPIO_Pin_14
#define RC_KEY2_PIN                         GPIO_Pin_13
#define RC_LED0_PIN                         GPIO_Pin_12
#define RC_LED1_PIN                         GPIO_Pin_11
#define RC_LED2_PIN                         GPIO_Pin_10
#define RC_LED3_PIN                         GPIO_Pin_7
#define RC_LED_ALL_PINS                     (RC_LED0_PIN | RC_LED1_PIN | RC_LED2_PIN | RC_LED3_PIN)

#define RC_KEY1_PRESSED()                   ((R32_PB_PIN & RC_KEY1_PIN) == 0)
#define RC_KEY2_PRESSED()                   ((R32_PB_PIN & RC_KEY2_PIN) == 0)

enum
{
    DEER_FIRE_IDLE,
    DEER_FIRE_ARMED_HELD,
    DEER_FIRE_CONFIRM_WAIT,
    DEER_FIRE_ACTIVE
};

enum
{
    BLE_STATE_IDLE,
    BLE_STATE_CONNECTING,
    BLE_STATE_CONNECTED,
    BLE_STATE_DISCONNECTING
};

enum
{
    BLE_DISC_STATE_IDLE,
    BLE_DISC_STATE_SVC,
    BLE_DISC_STATE_RX_CHAR,
    BLE_DISC_STATE_TX_CHAR,
    BLE_DISC_STATE_CCCD,
};

typedef struct
{
    uint8_t addr[B_ADDR_LEN];
    uint8_t addrType;
    uint8_t valid;
} deerBondSlot_t;

typedef struct
{
    uint32_t magic;
    uint32_t remoteId;
    uint32_t bindKey;
    deerBondSlot_t slots[CENTRAL_MAX_CONNECTION];
} deerBondStore_t;

static uint8_t centralTaskId;
static uint8_t centralScanRes;
static gapDevRec_t centralDevList[DEFAULT_MAX_SCAN_RES];
static centralConnItem_t centralConnList[CENTRAL_MAX_CONNECTION];
static deerBondStore_t deerBondStore;
static uint8_t deerPairingMode;
static uint8_t deerKeyTicks;
static uint8_t deerKeyArmed = TRUE;
static uint8_t deerControlCounter;
static uint8_t deerFireState;
static uint8_t deerFireChannel;
static uint8_t deerFireSeq;
static uint8_t deerFireArmTicks;
static uint8_t deerFireConfirmTicks;
static uint8_t deerSelfTestTicks = DEER_SELF_TEST_HALF_TICKS;
static uint8_t deerLedTick;
static uint8_t deerLed2BlinkHalfTicks;
static uint8_t deerPairSuccessTicks;

static const uint8_t deerSvcUuid[ATT_BT_UUID_SIZE] = {0xF0, 0xFF};
static const uint8_t deerRxUuid[ATT_BT_UUID_SIZE]  = {0xF2, 0xFF};
static const uint8_t deerTxUuid[ATT_BT_UUID_SIZE]  = {0xF1, 0xFF};

static void centralProcessGATTMsg(gattMsgEvent_t *pMsg);
static void centralRssiCB(uint16_t connHandle, int8_t rssi);
static void centralEventCB(gapRoleEvent_t *pEvent);
static void centralHciMTUChangeCB(uint16_t connHandle, uint16_t maxTxOctets, uint16_t maxRxOctets);
static void centralPasscodeCB(uint8_t *deviceAddr, uint16_t connectionHandle, uint8_t uiInputs, uint8_t uiOutputs);
static void centralPairStateCB(uint16_t connHandle, uint8_t state, uint8_t status);
static void central_ProcessTMOSMsg(tmos_event_hdr_t *pMsg);
static uint16_t centralConn_ProcessEvent(uint8_t task_id, uint16_t events);
static void centralGATTDiscoveryEvent(uint8_t connItem, gattMsgEvent_t *pMsg);
static void centralStartDiscovery(uint8_t connItem);
static void centralAddDeviceInfo(uint8_t *pAddr, uint8_t addrType, uint8_t dataLen, uint8_t *pEvtData);
static void centralInitConnItem(uint8_t task_id, centralConnItem_t *centralConnList);
static void centralStartScan(void);
static uint8_t centralFindConnByTask(uint8_t task_id);
static uint8_t centralFindConnByHandle(uint16_t connHandle);
static uint8_t deerAddrInBond(uint8_t *addr, uint8_t *slotIndex);
static int8_t deerFindFreeBondSlot(void);
static void deerLoadBonds(void);
static void deerSaveBonds(void);
static void deerMakePacket(uint8_t cmd, uint8_t *buf);
static void deerSendPacket(uint8_t connItem, uint8_t cmd);
static void deerSendControl(uint8_t connItem, uint8_t cmd, uint8_t channel, uint8_t seq);
static void deerBroadcastControl(uint8_t cmd, uint8_t channel, uint8_t seq);
static uint8_t deerNamePrefixMatch(uint8_t dataLen, uint8_t *pEvtData);
static uint8_t deerAlreadyConnected(uint8_t *addr);
static uint8_t deerHasAnyBond(void);
static uint8_t deerBondCount(void);
static void deerGpioInit(void);
static void deerLedSet(uint8_t led, uint8_t on);
static uint8_t deerAnyAuthorized(void);
static void deerLedProcess(void);
static void deerKeyProcess(void);
static uint8_t deerChannelPressed(uint8_t channel);
static void deerEnterPairingMode(void);

static gapCentralRoleCB_t centralRoleCB = {
    centralRssiCB,
    centralEventCB,
    centralHciMTUChangeCB
};

static gapBondCBs_t centralBondCB = {
    centralPasscodeCB,
    centralPairStateCB
};

void Central_Init()
{
    centralTaskId = TMOS_ProcessEventRegister(Central_ProcessEvent);

    GAP_SetParamValue(TGAP_DISC_SCAN, DEFAULT_SCAN_DURATION);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MIN, DEFAULT_MIN_CONNECTION_INTERVAL);
    GAP_SetParamValue(TGAP_CONN_EST_INT_MAX, DEFAULT_MAX_CONNECTION_INTERVAL);
    GAP_SetParamValue(TGAP_CONN_EST_SUPERV_TIMEOUT, DEFAULT_CONNECTION_TIMEOUT);

    {
        uint32_t passkey = DEFAULT_PASSCODE;
        uint8_t pairMode = DEFAULT_PAIRING_MODE;
        uint8_t mitm = DEFAULT_MITM_MODE;
        uint8_t ioCap = DEFAULT_IO_CAPABILITIES;
        uint8_t bonding = DEFAULT_BONDING_MODE;

        GAPBondMgr_SetParameter(GAPBOND_CENT_DEFAULT_PASSCODE, sizeof(uint32_t), &passkey);
        GAPBondMgr_SetParameter(GAPBOND_CENT_PAIRING_MODE, sizeof(uint8_t), &pairMode);
        GAPBondMgr_SetParameter(GAPBOND_CENT_MITM_PROTECTION, sizeof(uint8_t), &mitm);
        GAPBondMgr_SetParameter(GAPBOND_CENT_IO_CAPABILITIES, sizeof(uint8_t), &ioCap);
        GAPBondMgr_SetParameter(GAPBOND_CENT_BONDING_ENABLED, sizeof(uint8_t), &bonding);
    }

    deerLoadBonds();
    PRINT("DEER central boot, bond count %d\n", deerBondCount());
    if(!deerHasAnyBond())
    {
        deerPairingMode = TRUE;
        tmos_start_task(centralTaskId, PAIRING_WINDOW_TIMEOUT_EVT, MS1_TO_SYSTEM_TIME(DEER_PAIR_WINDOW_MS));
        PRINT("DEER no bond, pairing window open\n");
    }
    centralInitConnItem(centralTaskId, centralConnList);
    deerGpioInit();

    GATT_InitClient();
    GATT_RegisterForInd(centralTaskId);

    tmos_set_event(centralTaskId, START_DEVICE_EVT);
    tmos_start_task(centralTaskId, START_PAIR_KEY_POLL_EVT, MS1_TO_SYSTEM_TIME(DEER_KEY_POLL_MS));
    tmos_start_task(centralTaskId, START_LED_EVT, MS1_TO_SYSTEM_TIME(DEER_LED_PERIOD_MS));
}

static void centralInitConnItem(uint8_t task_id, centralConnItem_t *list)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        list[i].taskID = TMOS_ProcessEventRegister(Central_ProcessEvent);
        list[i].connHandle = GAP_CONNHANDLE_INIT;
        list[i].state = BLE_STATE_IDLE;
        list[i].discState = BLE_DISC_STATE_IDLE;
        list[i].procedureInProgress = FALSE;
        list[i].svcStartHdl = 0;
        list[i].svcEndHdl = 0;
        list[i].charHdl = 0;
        list[i].txHdl = 0;
        list[i].cccHdl = 0;
        list[i].addrType = 0;
        list[i].bondedIndex = 0xFF;
        list[i].authorized = FALSE;
        list[i].pairing = FALSE;
        memset(list[i].peerAddr, 0, B_ADDR_LEN);
    }
}

uint16_t Central_ProcessEvent(uint8_t task_id, uint16_t events)
{
    if(events & SYS_EVENT_MSG)
    {
        uint8_t *pMsg;
        if((pMsg = tmos_msg_receive(centralTaskId)) != NULL)
        {
            central_ProcessTMOSMsg((tmos_event_hdr_t *)pMsg);
            tmos_msg_deallocate(pMsg);
        }
        return (events ^ SYS_EVENT_MSG);
    }

    if(events & START_DEVICE_EVT)
    {
        GAPRole_CentralStartDevice(centralTaskId, &centralBondCB, &centralRoleCB);
        return (events ^ START_DEVICE_EVT);
    }

    if(events & START_SCAN_EVT)
    {
        centralStartScan();
        return (events ^ START_SCAN_EVT);
    }

    if(events & START_PAIR_KEY_POLL_EVT)
    {
        deerKeyProcess();
        tmos_start_task(centralTaskId, START_PAIR_KEY_POLL_EVT, MS1_TO_SYSTEM_TIME(DEER_KEY_POLL_MS));
        return (events ^ START_PAIR_KEY_POLL_EVT);
    }

    if(events & START_LED_EVT)
    {
        deerLedProcess();
        tmos_start_task(centralTaskId, START_LED_EVT, MS1_TO_SYSTEM_TIME(DEER_LED_PERIOD_MS));
        return (events ^ START_LED_EVT);
    }

    if(events & PAIRING_WINDOW_TIMEOUT_EVT)
    {
        deerPairingMode = FALSE;
        PRINT("DEER pairing window closed\n");
        centralStartScan();
        return (events ^ PAIRING_WINDOW_TIMEOUT_EVT);
    }

    if(events & ESTABLISH_LINK_TIMEOUT_EVT)
    {
        GAPRole_TerminateLink(INVALID_CONNHANDLE);
        return (events ^ ESTABLISH_LINK_TIMEOUT_EVT);
    }

    if(centralFindConnByTask(task_id) < CENTRAL_MAX_CONNECTION)
    {
        return centralConn_ProcessEvent(task_id, events);
    }

    return 0;
}

static uint16_t centralConn_ProcessEvent(uint8_t task_id, uint16_t events)
{
    uint8_t connItem = centralFindConnByTask(task_id);
    centralConnItem_t *pConn;

    if(connItem == CENTRAL_MAX_CONNECTION)
    {
        return 0;
    }

    pConn = &centralConnList[connItem];

    if(events & START_SVC_DISCOVERY_EVT)
    {
        PRINT("DEER start discovery conn %x item %d\n", pConn->connHandle, connItem);
        centralStartDiscovery(connItem);
        return (events ^ START_SVC_DISCOVERY_EVT);
    }

    if(events & START_PARAM_UPDATE_EVT)
    {
        GAPRole_UpdateLink(pConn->connHandle,
                           DEFAULT_UPDATE_MIN_CONN_INTERVAL,
                           DEFAULT_UPDATE_MAX_CONN_INTERVAL,
                           DEFAULT_UPDATE_SLAVE_LATENCY,
                           DEFAULT_UPDATE_CONN_TIMEOUT);
        return (events ^ START_PARAM_UPDATE_EVT);
    }

    if(events & START_WRITE_CCCD_EVT)
    {
        if(pConn->procedureInProgress == FALSE && pConn->cccHdl != 0)
        {
            PRINT("DEER write cccd conn %x item %d hdl %x\n", pConn->connHandle, connItem, pConn->cccHdl);
            attWriteReq_t req;
            req.cmd = FALSE;
            req.sig = FALSE;
            req.handle = pConn->cccHdl;
            req.len = 2;
            req.pValue = GATT_bm_alloc(pConn->connHandle, ATT_WRITE_REQ, req.len, NULL, 0);
            if(req.pValue != NULL)
            {
                req.pValue[0] = 1;
                req.pValue[1] = 0;
                if(GATT_WriteCharValue(pConn->connHandle, &req, centralTaskId) == SUCCESS)
                {
                    pConn->procedureInProgress = TRUE;
                }
                else
                {
                    GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_REQ);
                }
            }
        }
        return (events ^ START_WRITE_CCCD_EVT);
    }

    if(events & START_AUTH_EVT)
    {
        if(pConn->charHdl != 0)
        {
            PRINT("DEER start auth conn %x item %d mode %s hdl %x\n",
                  pConn->connHandle,
                  connItem,
                  pConn->pairing ? "PAIR" : "AUTH",
                  pConn->charHdl);
            deerSendPacket(connItem, pConn->pairing ? DEER_CMD_PAIR_REQ : DEER_CMD_AUTH_REQ);
        }
        else
        {
            PRINT("DEER auth skipped conn %x item %d no char hdl\n", pConn->connHandle, connItem);
        }
        return (events ^ START_AUTH_EVT);
    }

    if(events & START_READ_OR_WRITE_EVT)
    {
        return (events ^ START_READ_OR_WRITE_EVT);
    }

    if(events & START_READ_RSSI_EVT)
    {
        GAPRole_ReadRssiCmd(pConn->connHandle);
        tmos_start_task(pConn->taskID, START_READ_RSSI_EVT, DEFAULT_RSSI_PERIOD);
        return (events ^ START_READ_RSSI_EVT);
    }

    return 0;
}

static void central_ProcessTMOSMsg(tmos_event_hdr_t *pMsg)
{
    if(pMsg->event == GATT_MSG_EVENT)
    {
        centralProcessGATTMsg((gattMsgEvent_t *)pMsg);
    }
}

static void centralProcessGATTMsg(gattMsgEvent_t *pMsg)
{
    uint8_t connItem = centralFindConnByHandle(pMsg->connHandle);
    centralConnItem_t *pConn;

    if(connItem == CENTRAL_MAX_CONNECTION)
    {
        GATT_bm_free(&pMsg->msg, pMsg->method);
        return;
    }

    pConn = &centralConnList[connItem];
    PRINT("DEER GATT msg conn %x method %x status %x disc %d proc %d auth %d pair %d\n",
          pMsg->connHandle,
          pMsg->method,
          pMsg->hdr.status,
          pConn->discState,
          pConn->procedureInProgress,
          pConn->authorized,
          pConn->pairing);
    if(pConn->state != BLE_STATE_CONNECTED)
    {
        GATT_bm_free(&pMsg->msg, pMsg->method);
        return;
    }

    if(pMsg->method == ATT_MTU_UPDATED_EVENT)
    {
        PRINT("MTU: %x\n", pMsg->msg.mtuEvt.MTU);
    }
    else if((pMsg->method == ATT_WRITE_RSP) ||
            ((pMsg->method == ATT_ERROR_RSP) && (pMsg->msg.errorRsp.reqOpcode == ATT_WRITE_REQ)))
    {
        pConn->procedureInProgress = FALSE;
        if(pMsg->method == ATT_ERROR_RSP)
        {
            PRINT("Write Error: %x\n", pMsg->msg.errorRsp.errCode);
        }
        else if(pConn->authorized == FALSE)
        {
            tmos_start_task(pConn->taskID, START_AUTH_EVT, DEFAULT_WRITE_CCCD_DELAY);
        }
    }
    else if(pMsg->method == ATT_HANDLE_VALUE_NOTI)
    {
        uint8_t *p = pMsg->msg.handleValueNoti.pValue;
        uint8_t len = pMsg->msg.handleValueNoti.len;

        if(len == DEER_PAIR_LEN && p[0] == DEER_PAIR_HEAD && p[10] == DEER_PAIR_TAIL)
        {
            if(p[1] == DEER_CMD_PAIR_OK && pConn->pairing)
            {
                int8_t slot = deerFindFreeBondSlot();
                if(slot >= 0)
                {
                    tmos_memcpy(deerBondStore.slots[slot].addr, pConn->peerAddr, B_ADDR_LEN);
                    deerBondStore.slots[slot].addrType = pConn->addrType;
                    deerBondStore.slots[slot].valid = TRUE;
                    pConn->bondedIndex = (uint8_t)slot;
                    deerSaveBonds();
                    PRINT("DEER paired slot %d\n", slot);
                }
                pConn->authorized = TRUE;
                pConn->pairing = FALSE;
                deerPairingMode = FALSE;
                deerPairSuccessTicks = 10;
                tmos_stop_task(centralTaskId, PAIRING_WINDOW_TIMEOUT_EVT);
                PRINT("DEER pair ok conn %x, bonds %d\n", pConn->connHandle, deerBondCount());
            }
            else if(p[1] == DEER_CMD_AUTH_OK)
            {
                pConn->authorized = TRUE;
                PRINT("DEER auth ok conn %x\n", pConn->connHandle);
            }
        }
        else if(len == DEER_CTRL_LEN && p[0] == DEER_CTRL_HEAD && p[5] == DEER_CTRL_TAIL)
        {
            if(p[1] == DEER_ACK_ACCEPT)
            {
                deerLed2BlinkHalfTicks = 2;
                PRINT("DEER ack accept ch %d seq %d\n", p[2], p[4]);
            }
            else if(p[1] == DEER_ACK_DONE)
            {
                deerLed2BlinkHalfTicks = 4;
                PRINT("DEER ack done ch %d seq %d\n", p[2], p[4]);
            }
            else if(p[1] == DEER_ACK_FAIL)
            {
                deerLed2BlinkHalfTicks = 10;
                PRINT("DEER ack fail ch %d seq %d\n", p[2], p[4]);
            }
        }
        else
        {
            PRINT("Notify len:%d first:%x\n", len, p[0]);
        }
    }
    else if(pConn->discState != BLE_DISC_STATE_IDLE)
    {
        centralGATTDiscoveryEvent(connItem, pMsg);
    }

    GATT_bm_free(&pMsg->msg, pMsg->method);
}

static void centralRssiCB(uint16_t connHandle, int8_t rssi)
{
    PRINT("RSSI -%d dB Conn - %x\n", -rssi, connHandle);
}

static void centralHciMTUChangeCB(uint16_t connHandle, uint16_t maxTxOctets, uint16_t maxRxOctets)
{
}

static void centralEventCB(gapRoleEvent_t *pEvent)
{
    switch(pEvent->gap.opcode)
    {
        case GAP_DEVICE_INIT_DONE_EVENT:
            PRINT("DEER central started\n");
            centralStartScan();
            break;

        case GAP_DEVICE_INFO_EVENT:
            centralAddDeviceInfo(pEvent->deviceInfo.addr,
                                 pEvent->deviceInfo.addrType,
                                 pEvent->deviceInfo.dataLen,
                                 pEvent->deviceInfo.pEvtData);
            break;

        case GAP_DEVICE_DISCOVERY_EVENT:
        {
            uint8_t i;
            if(centralScanRes == 0)
            {
                centralStartScan();
                break;
            }

            for(i = 0; i < centralScanRes; i++)
            {
                if(!deerAlreadyConnected(centralDevList[i].addr))
                {
                    PRINT("DEER connecting %x %x %x %x %x %x\n",
                          centralDevList[i].addr[0], centralDevList[i].addr[1], centralDevList[i].addr[2],
                          centralDevList[i].addr[3], centralDevList[i].addr[4], centralDevList[i].addr[5]);
                    GAPRole_CentralEstablishLink(DEFAULT_LINK_HIGH_DUTY_CYCLE,
                                                 DEFAULT_LINK_WHITE_LIST,
                                                 centralDevList[i].addrType,
                                                 centralDevList[i].addr);
                    tmos_start_task(centralTaskId, ESTABLISH_LINK_TIMEOUT_EVT, ESTABLISH_LINK_TIMEOUT);
                    break;
                }
            }

            if(i == centralScanRes)
            {
                centralStartScan();
            }
        }
        break;

        case GAP_LINK_ESTABLISHED_EVENT:
            tmos_stop_task(centralTaskId, ESTABLISH_LINK_TIMEOUT_EVT);
            if(pEvent->gap.hdr.status == SUCCESS)
            {
                uint8_t connItem;
                uint8_t slotIndex = 0xFF;

                for(connItem = 0; connItem < CENTRAL_MAX_CONNECTION; connItem++)
                {
                    if(centralConnList[connItem].connHandle == GAP_CONNHANDLE_INIT)
                    {
                        break;
                    }
                }

                if(connItem == CENTRAL_MAX_CONNECTION)
                {
                    GAPRole_TerminateLink(pEvent->linkCmpl.connectionHandle);
                    PRINT("Connection max\n");
                    break;
                }

                centralConnList[connItem].state = BLE_STATE_CONNECTED;
                centralConnList[connItem].connHandle = pEvent->linkCmpl.connectionHandle;
                centralConnList[connItem].addrType = pEvent->linkCmpl.devAddrType;
                tmos_memcpy(centralConnList[connItem].peerAddr, pEvent->linkCmpl.devAddr, B_ADDR_LEN);
                centralConnList[connItem].pairing = deerPairingMode;
                centralConnList[connItem].authorized = FALSE;
                centralConnList[connItem].bondedIndex = deerAddrInBond(pEvent->linkCmpl.devAddr, &slotIndex) ? slotIndex : 0xFF;

                PRINT("DEER connected conn %x item %d mode %s bondSlot %d\n",
                      pEvent->linkCmpl.connectionHandle,
                      connItem,
                      centralConnList[connItem].pairing ? "PAIR" : "AUTH",
                      centralConnList[connItem].bondedIndex);
                tmos_start_task(centralConnList[connItem].taskID, START_SVC_DISCOVERY_EVT, DEFAULT_SVC_DISCOVERY_DELAY);
                tmos_start_task(centralConnList[connItem].taskID, START_PARAM_UPDATE_EVT, DEFAULT_PARAM_UPDATE_DELAY);
                tmos_start_task(centralConnList[connItem].taskID, START_READ_RSSI_EVT, DEFAULT_RSSI_PERIOD);

                centralStartScan();
            }
            else
            {
                PRINT("Connect failed %x\n", pEvent->gap.hdr.status);
                centralStartScan();
            }
            break;

        case GAP_LINK_TERMINATED_EVENT:
        {
            uint8_t connItem = centralFindConnByHandle(pEvent->linkTerminate.connectionHandle);
            if(connItem < CENTRAL_MAX_CONNECTION)
            {
                PRINT("Disconnected conn %x reason %x\n", centralConnList[connItem].connHandle, pEvent->linkTerminate.reason);
                tmos_stop_task(centralConnList[connItem].taskID, START_READ_RSSI_EVT);
                tmos_stop_task(centralConnList[connItem].taskID, START_READ_OR_WRITE_EVT);
                centralConnList[connItem].state = BLE_STATE_IDLE;
                centralConnList[connItem].connHandle = GAP_CONNHANDLE_INIT;
                centralConnList[connItem].discState = BLE_DISC_STATE_IDLE;
                centralConnList[connItem].procedureInProgress = FALSE;
                centralConnList[connItem].charHdl = 0;
                centralConnList[connItem].txHdl = 0;
                centralConnList[connItem].cccHdl = 0;
                centralConnList[connItem].authorized = FALSE;
                centralConnList[connItem].pairing = FALSE;
                PRINT("DEER link down, authorized left %d\n", deerAnyAuthorized());
            }
            centralStartScan();
        }
        break;

        case GAP_LINK_PARAM_UPDATE_EVENT:
            PRINT("Update %x - Int %x\n", pEvent->linkUpdate.connectionHandle, pEvent->linkUpdate.connInterval);
            break;

        default:
            break;
    }
}

static void centralPairStateCB(uint16_t connHandle, uint8_t state, uint8_t status)
{
}

static void centralPasscodeCB(uint8_t *deviceAddr, uint16_t connectionHandle, uint8_t uiInputs, uint8_t uiOutputs)
{
    GAPBondMgr_PasscodeRsp(connectionHandle, SUCCESS, DEFAULT_PASSCODE);
}

static void centralStartDiscovery(uint8_t connItem)
{
    centralConnItem_t *pConn = &centralConnList[connItem];
    pConn->charHdl = 0;
    pConn->txHdl = 0;
    pConn->cccHdl = 0;
    pConn->discState = BLE_DISC_STATE_RX_CHAR;
    pConn->procedureInProgress = TRUE;

    {
        attReadByTypeReq_t req;
        req.startHandle = 1;
        req.endHandle = 0xFFFF;
        req.type.len = ATT_BT_UUID_SIZE;
        tmos_memcpy(req.type.uuid, deerRxUuid, ATT_BT_UUID_SIZE);
        GATT_DiscCharsByUUID(pConn->connHandle, &req, centralTaskId);
    }
}

static void centralGATTDiscoveryEvent(uint8_t connItem, gattMsgEvent_t *pMsg)
{
    attReadByTypeReq_t req;
    centralConnItem_t *pConn = &centralConnList[connItem];

    PRINT("DEER discovery evt conn %x item %d state %d method %x status %x\n",
          pConn->connHandle,
          connItem,
          pConn->discState,
          pMsg->method,
          pMsg->hdr.status);

    if(pConn->discState == BLE_DISC_STATE_RX_CHAR)
    {
        if(pMsg->method == ATT_READ_BY_TYPE_RSP && pMsg->msg.readByTypeRsp.numPairs > 0 && pMsg->msg.readByTypeRsp.len == CHAR_DESC_HDL_UUID16_LEN)
        {
            uint8_t i;
            uint8_t *pHandleValuePairList = pMsg->msg.readByTypeRsp.pDataList;
            PRINT("DEER rx char rsp numPairs %d len %d conn %x item %d\n",
                  pMsg->msg.readByTypeRsp.numPairs,
                  pMsg->msg.readByTypeRsp.len,
                  pConn->connHandle,
                  connItem);
            for(i = 0; i < pMsg->msg.readByTypeRsp.numPairs; i++)
            {
                uint16_t handle = BUILD_UINT16(pHandleValuePairList[3], pHandleValuePairList[4]);
                if(tmos_memcmp(&pHandleValuePairList[5], (uint8_t *)deerRxUuid, ATT_BT_UUID_SIZE))
                {
                    pConn->charHdl = handle;
                    PRINT("Found BLE_UART RX hdl %x\n", pConn->charHdl);
                }
                pHandleValuePairList += CHAR_DESC_HDL_UUID16_LEN;
            }
        }

        if((pMsg->method == ATT_READ_BY_TYPE_RSP && pMsg->hdr.status == bleProcedureComplete) ||
           (pMsg->method == ATT_ERROR_RSP))
        {
            pConn->procedureInProgress = FALSE;
            if(pConn->charHdl != 0)
            {
                pConn->discState = BLE_DISC_STATE_TX_CHAR;
                pConn->procedureInProgress = TRUE;
                PRINT("DEER rx char found, start tx char search conn %x item %d\n", pConn->connHandle, connItem);
                {
                    attReadByTypeReq_t req;
                    req.startHandle = 1;
                    req.endHandle = 0xFFFF;
                    req.type.len = ATT_BT_UUID_SIZE;
                    tmos_memcpy(req.type.uuid, deerTxUuid, ATT_BT_UUID_SIZE);
                    GATT_DiscCharsByUUID(pConn->connHandle, &req, centralTaskId);
                }
            }
            else
            {
                PRINT("DEER rx char not found conn %x item %d\n", pConn->connHandle, connItem);
            }
        }
    }
    else if(pConn->discState == BLE_DISC_STATE_TX_CHAR)
    {
        if(pMsg->method == ATT_READ_BY_TYPE_RSP && pMsg->msg.readByTypeRsp.numPairs > 0 && pMsg->msg.readByTypeRsp.len == CHAR_DESC_HDL_UUID16_LEN)
        {
            uint8_t i;
            uint8_t *pHandleValuePairList = pMsg->msg.readByTypeRsp.pDataList;
            PRINT("DEER tx char rsp numPairs %d len %d conn %x item %d\n",
                  pMsg->msg.readByTypeRsp.numPairs,
                  pMsg->msg.readByTypeRsp.len,
                  pConn->connHandle,
                  connItem);
            for(i = 0; i < pMsg->msg.readByTypeRsp.numPairs; i++)
            {
                uint16_t handle = BUILD_UINT16(pHandleValuePairList[3], pHandleValuePairList[4]);
                if(tmos_memcmp(&pHandleValuePairList[5], (uint8_t *)deerTxUuid, ATT_BT_UUID_SIZE))
                {
                    pConn->txHdl = handle;
                    pConn->cccHdl = pConn->txHdl + 1;
                    PRINT("Found BLE_UART TX hdl %x cccd %x\n", pConn->txHdl, pConn->cccHdl);
                }
                pHandleValuePairList += CHAR_DESC_HDL_UUID16_LEN;
            }
        }

        if((pMsg->method == ATT_READ_BY_TYPE_RSP && pMsg->hdr.status == bleProcedureComplete) ||
           (pMsg->method == ATT_ERROR_RSP))
        {
            pConn->procedureInProgress = FALSE;
            pConn->discState = BLE_DISC_STATE_IDLE;
            if(pConn->charHdl != 0 && pConn->txHdl != 0 && pConn->cccHdl != 0)
            {
                tmos_start_task(pConn->taskID, START_WRITE_CCCD_EVT, DEFAULT_WRITE_CCCD_DELAY);
            }
            else
            {
                PRINT("DEER tx char not found conn %x item %d rx %x tx %x cccd %x\n",
                      pConn->connHandle,
                      connItem,
                      pConn->charHdl,
                      pConn->txHdl,
                      pConn->cccHdl);
            }
        }
    }
}

static void centralAddDeviceInfo(uint8_t *pAddr, uint8_t addrType, uint8_t dataLen, uint8_t *pEvtData)
{
    uint8_t i;
    uint8_t slotIndex;
    uint8_t accept = FALSE;

    if(deerAlreadyConnected(pAddr))
    {
        return;
    }

    if(deerPairingMode)
    {
        accept = deerNamePrefixMatch(dataLen, pEvtData);
    }
    else
    {
        accept = deerAddrInBond(pAddr, &slotIndex);
    }

    if(!accept || centralScanRes >= DEFAULT_MAX_SCAN_RES)
    {
        return;
    }

    for(i = 0; i < centralScanRes; i++)
    {
        if(tmos_memcmp(pAddr, centralDevList[i].addr, B_ADDR_LEN))
        {
            return;
        }
    }

    tmos_memcpy(centralDevList[centralScanRes].addr, pAddr, B_ADDR_LEN);
    centralDevList[centralScanRes].addrType = addrType;
    centralScanRes++;
    PRINT("DEER candidate %d type %d addr %x:%x:%x:%x:%x:%x mode %s\n",
          centralScanRes,
          addrType,
          pAddr[5], pAddr[4], pAddr[3], pAddr[2], pAddr[1], pAddr[0],
          deerPairingMode ? "PAIR" : "RECONNECT");
}

static void centralStartScan(void)
{
    uint8_t i;
    uint8_t needScan = deerPairingMode;

    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(deerBondStore.slots[i].valid && !deerAlreadyConnected(deerBondStore.slots[i].addr))
        {
            needScan = TRUE;
            break;
        }
    }

    if(!needScan)
    {
        return;
    }

    centralScanRes = 0;
    PRINT("DEER scan start mode %s bonds %d\n", deerPairingMode ? "PAIR" : "RECONNECT", deerBondCount());
    GAPRole_CentralStartDiscovery(DEFAULT_DISCOVERY_MODE,
                                  DEFAULT_DISCOVERY_ACTIVE_SCAN,
                                  DEFAULT_DISCOVERY_WHITE_LIST);
}

static uint8_t deerNamePrefixMatch(uint8_t dataLen, uint8_t *pEvtData)
{
    uint8_t i = 0;

    while(i + 1 < dataLen)
    {
        uint8_t fieldLen = pEvtData[i];
        uint8_t adType;

        if(fieldLen == 0 || (i + fieldLen) >= dataLen)
        {
            break;
        }

        adType = pEvtData[i + 1];
        if((adType == GAP_ADTYPE_LOCAL_NAME_COMPLETE || adType == GAP_ADTYPE_LOCAL_NAME_SHORT) &&
           fieldLen >= (DEER_NAME_PREFIX_LEN + 1))
        {
            if(tmos_memcmp(&pEvtData[i + 2], (uint8_t *)DEER_NAME_PREFIX, DEER_NAME_PREFIX_LEN))
            {
                return TRUE;
            }
        }
        i += fieldLen + 1;
    }

    return FALSE;
}

static uint8_t deerAlreadyConnected(uint8_t *addr)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(centralConnList[i].connHandle != GAP_CONNHANDLE_INIT &&
           tmos_memcmp(addr, centralConnList[i].peerAddr, B_ADDR_LEN))
        {
            return TRUE;
        }
    }
    return FALSE;
}

static uint8_t deerHasAnyBond(void)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(deerBondStore.slots[i].valid)
        {
            return TRUE;
        }
    }
    return FALSE;
}

static uint8_t deerBondCount(void)
{
    uint8_t i;
    uint8_t count = 0;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(deerBondStore.slots[i].valid)
        {
            count++;
        }
    }
    return count;
}

static uint8_t centralFindConnByTask(uint8_t task_id)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(centralConnList[i].taskID == task_id)
        {
            return i;
        }
    }
    return CENTRAL_MAX_CONNECTION;
}

static uint8_t centralFindConnByHandle(uint16_t connHandle)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(centralConnList[i].connHandle == connHandle)
        {
            return i;
        }
    }
    return CENTRAL_MAX_CONNECTION;
}

static uint8_t deerAddrInBond(uint8_t *addr, uint8_t *slotIndex)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(deerBondStore.slots[i].valid && tmos_memcmp(addr, deerBondStore.slots[i].addr, B_ADDR_LEN))
        {
            if(slotIndex != NULL)
            {
                *slotIndex = i;
            }
            return TRUE;
        }
    }
    return FALSE;
}

static int8_t deerFindFreeBondSlot(void)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(!deerBondStore.slots[i].valid)
        {
            return (int8_t)i;
        }
    }
    return -1;
}

static void deerLoadBonds(void)
{
    EEPROM_READ(DEER_BOND_FLASH_ADDR, (uint32_t *)&deerBondStore, sizeof(deerBondStore));
    if(deerBondStore.magic != DEER_BOND_MAGIC)
    {
        memset(&deerBondStore, 0, sizeof(deerBondStore));
        deerBondStore.magic = DEER_BOND_MAGIC;
        deerBondStore.remoteId = tmos_rand();
        deerBondStore.remoteId |= ((uint32_t)tmos_rand() << 16);
        deerBondStore.bindKey = tmos_rand();
        deerBondStore.bindKey |= ((uint32_t)tmos_rand() << 16);
        deerSaveBonds();
    }
}

static void deerSaveBonds(void)
{
    EEPROM_ERASE(DEER_BOND_FLASH_ADDR, DEER_BOND_FLASH_SIZE);
    EEPROM_WRITE(DEER_BOND_FLASH_ADDR, (uint32_t *)&deerBondStore, sizeof(deerBondStore));
}

static void deerMakePacket(uint8_t cmd, uint8_t *buf)
{
    buf[0] = DEER_PAIR_HEAD;
    buf[1] = cmd;
    buf[2] = (uint8_t)(deerBondStore.remoteId);
    buf[3] = (uint8_t)(deerBondStore.remoteId >> 8);
    buf[4] = (uint8_t)(deerBondStore.remoteId >> 16);
    buf[5] = (uint8_t)(deerBondStore.remoteId >> 24);
    buf[6] = (uint8_t)(deerBondStore.bindKey);
    buf[7] = (uint8_t)(deerBondStore.bindKey >> 8);
    buf[8] = (uint8_t)(deerBondStore.bindKey >> 16);
    buf[9] = (uint8_t)(deerBondStore.bindKey >> 24);
    buf[10] = DEER_PAIR_TAIL;
}

static void deerSendPacket(uint8_t connItem, uint8_t cmd)
{
    uint8_t buf[DEER_PAIR_LEN];
    attWriteReq_t req;
    centralConnItem_t *pConn = &centralConnList[connItem];

    PRINT("DEER send %s conn %x item %d\n",
          (cmd == DEER_CMD_PAIR_REQ) ? "PAIR_REQ" : "AUTH_REQ",
          pConn->connHandle,
          connItem);

    deerMakePacket(cmd, buf);
    req.cmd = TRUE;
    req.sig = FALSE;
    req.handle = pConn->charHdl;
    req.len = DEER_PAIR_LEN;
    req.pValue = GATT_bm_alloc(pConn->connHandle, ATT_WRITE_CMD, req.len, NULL, 0);
    if(req.pValue != NULL)
    {
        tmos_memcpy(req.pValue, buf, req.len);
        if(GATT_WriteNoRsp(pConn->connHandle, &req) != SUCCESS)
        {
            PRINT("DEER send failed conn %x item %d\n", pConn->connHandle, connItem);
            GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_CMD);
        }
        else
        {
            PRINT("DEER send queued conn %x item %d\n", pConn->connHandle, connItem);
        }
    }
    else
    {
        PRINT("DEER send alloc fail conn %x item %d\n", pConn->connHandle, connItem);
    }
}

static void deerSendControl(uint8_t connItem, uint8_t cmd, uint8_t channel, uint8_t seq)
{
    uint8_t buf[DEER_CTRL_LEN];
    attWriteReq_t req;
    centralConnItem_t *pConn = &centralConnList[connItem];

    buf[0] = DEER_CTRL_HEAD;
    buf[1] = cmd;
    buf[2] = channel;
    buf[3] = DEER_TARGET_ALL;
    buf[4] = seq;
    buf[5] = DEER_CTRL_TAIL;

    if(!pConn->authorized || pConn->charHdl == 0)
    {
        return;
    }

    req.cmd = TRUE;
    req.sig = FALSE;
    req.handle = pConn->charHdl;
    req.len = DEER_CTRL_LEN;
    req.pValue = GATT_bm_alloc(pConn->connHandle, ATT_WRITE_CMD, req.len, NULL, 0);
    if(req.pValue != NULL)
    {
        tmos_memcpy(req.pValue, buf, req.len);
        if(GATT_WriteNoRsp(pConn->connHandle, &req) != SUCCESS)
        {
            GATT_bm_free((gattMsg_t *)&req, ATT_WRITE_CMD);
        }
    }
}

static void deerBroadcastControl(uint8_t cmd, uint8_t channel, uint8_t seq)
{
    uint8_t i;
    deerControlCounter++;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(centralConnList[i].connHandle != GAP_CONNHANDLE_INIT && centralConnList[i].authorized)
        {
            deerSendControl(i, cmd, channel, seq);
        }
    }
}

static void deerGpioInit(void)
{
    GPIOB_SetBits(RC_LED_ALL_PINS);
    GPIOB_ModeCfg(RC_LED_ALL_PINS, GPIO_ModeOut_PP_5mA);
    GPIOB_SetBits(RC_KEY1_PIN | RC_KEY2_PIN);
    GPIOB_ModeCfg(RC_KEY1_PIN | RC_KEY2_PIN, GPIO_ModeIN_PU);
}

static void deerLedSet(uint8_t led, uint8_t on)
{
    uint32_t pin = 0;
    if(led == 0) pin = RC_LED0_PIN;
    else if(led == 1) pin = RC_LED1_PIN;
    else if(led == 2) pin = RC_LED2_PIN;
    else if(led == 3) pin = RC_LED3_PIN;

    if(pin == 0)
    {
        return;
    }
    if(on)
    {
        GPIOB_ResetBits(pin);
    }
    else
    {
        GPIOB_SetBits(pin);
    }
}

static uint8_t deerAnyAuthorized(void)
{
    uint8_t i;
    for(i = 0; i < CENTRAL_MAX_CONNECTION; i++)
    {
        if(centralConnList[i].connHandle != GAP_CONNHANDLE_INIT && centralConnList[i].authorized)
        {
            return TRUE;
        }
    }
    return FALSE;
}

static void deerLedProcess(void)
{
    deerLedTick++;

    if(deerSelfTestTicks)
    {
        uint8_t on = (deerSelfTestTicks & 1) ? TRUE : FALSE;
        deerLedSet(0, on);
        deerLedSet(1, on);
        deerLedSet(2, on);
        deerLedSet(3, on);
        deerSelfTestTicks--;
        return;
    }

    deerLedSet(0, ((deerLedTick / 5) & 1) ? TRUE : FALSE);

    if(deerFireState == DEER_FIRE_ARMED_HELD || deerFireState == DEER_FIRE_CONFIRM_WAIT)
    {
        deerLedSet(1, (deerLedTick & 1) ? TRUE : FALSE);
    }
    else
    {
        deerLedSet(1, deerFireState == DEER_FIRE_ACTIVE);
    }

    if(deerLed2BlinkHalfTicks)
    {
        deerLedSet(2, deerLed2BlinkHalfTicks & 1);
        deerLed2BlinkHalfTicks--;
    }
    else
    {
        if(deerAnyAuthorized())
        {
            deerLedSet(2, TRUE);
        }
        else if(deerHasAnyBond())
        {
            deerLedSet(2, ((deerLedTick / 5) & 1) ? TRUE : FALSE);
        }
        else
        {
            deerLedSet(2, FALSE);
        }
    }

    if(deerPairingMode)
    {
        deerLedSet(3, deerLedTick & 1);
    }
    else if(deerPairSuccessTicks)
    {
        deerLedSet(3, TRUE);
        deerPairSuccessTicks--;
    }
    else
    {
        deerLedSet(3, FALSE);
    }
}

static uint8_t deerChannelPressed(uint8_t channel)
{
    if(channel == 1)
    {
        return RC_KEY1_PRESSED() ? TRUE : FALSE;
    }
    if(channel == 2)
    {
        return RC_KEY2_PRESSED() ? TRUE : FALSE;
    }
    return FALSE;
}

static void deerKeyProcess(void)
{
    uint8_t key1 = RC_KEY1_PRESSED() ? TRUE : FALSE;
    uint8_t key2 = RC_KEY2_PRESSED() ? TRUE : FALSE;

    if(key1 && key2)
    {
        if(deerKeyTicks < 0xFF)
        {
            deerKeyTicks++;
        }
        if(deerKeyArmed && deerKeyTicks >= DEER_LONG_PRESS_TICKS)
        {
            deerKeyArmed = FALSE;
            deerEnterPairingMode();
        }
    }
    else
    {
        deerKeyTicks = 0;
        deerKeyArmed = TRUE;
    }

    switch(deerFireState)
    {
        case DEER_FIRE_IDLE:
            if(key1 ^ key2)
            {
                if(deerFireArmTicks < 0xFF)
                {
                    deerFireArmTicks++;
                }
                if(deerFireArmTicks >= DEER_FIRE_ARM_TICKS)
                {
                    deerFireChannel = key1 ? 1 : 2;
                    deerFireState = DEER_FIRE_ARMED_HELD;
                }
            }
            else
            {
                deerFireArmTicks = 0;
            }
            break;

        case DEER_FIRE_ARMED_HELD:
            if(!deerChannelPressed(deerFireChannel))
            {
                deerFireConfirmTicks = DEER_FIRE_CONFIRM_TICKS;
                deerFireState = DEER_FIRE_CONFIRM_WAIT;
            }
            break;

        case DEER_FIRE_CONFIRM_WAIT:
            if(deerFireConfirmTicks)
            {
                deerFireConfirmTicks--;
            }
            else
            {
                deerFireState = DEER_FIRE_IDLE;
                deerFireArmTicks = 0;
                break;
            }

            if(deerChannelPressed(deerFireChannel))
            {
                if(!deerAnyAuthorized())
                {
                    deerLed2BlinkHalfTicks = 10;
                    deerFireState = DEER_FIRE_IDLE;
                    deerFireArmTicks = 0;
                    break;
                }
                deerFireSeq++;
                deerBroadcastControl(DEER_CMD_FIRE_START, deerFireChannel, deerFireSeq);
                deerFireState = DEER_FIRE_ACTIVE;
            }
            break;

        case DEER_FIRE_ACTIVE:
            if(deerChannelPressed(deerFireChannel))
            {
                deerBroadcastControl(DEER_CMD_FIRE_HOLD, deerFireChannel, deerFireSeq);
            }
            else
            {
                deerBroadcastControl(DEER_CMD_FIRE_STOP, deerFireChannel, deerFireSeq);
                deerFireState = DEER_FIRE_IDLE;
                deerFireArmTicks = 0;
            }
            break;
    }
}

static void deerEnterPairingMode(void)
{
    deerPairingMode = TRUE;
    tmos_stop_task(centralTaskId, PAIRING_WINDOW_TIMEOUT_EVT);
    tmos_start_task(centralTaskId, PAIRING_WINDOW_TIMEOUT_EVT, MS1_TO_SYSTEM_TIME(DEER_PAIR_WINDOW_MS));
    PRINT("DEER pairing window open\n");
    centralStartScan();
}

/************************ endfile @ central **************************/

