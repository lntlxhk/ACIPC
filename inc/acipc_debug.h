/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/************************************************************************//*                                                                      */
/* Title: Application Communication IPC Driver                          */
/*                                                                      */
/* Filename: acipc.h                                                    */
/*                                                                      */
/* Author:   Eli Levy                                                   */
/*                                                                      */
/* Project, Target, subsystem: Tavor, Arbel, HAL     			    	*/
/*												                        */
/* Remarks: -                                                           */
/*    										                        	*/
/* Created: 24/12/2006                                                  */
/*                                                                      */
/* Modified:                                                            */
/************************************************************************/

#if !(defined _ACIPC_DEBUG_H_)
#define _ACIPC_DEBUG_H_

#include "global_types.h"


/*----------- Global defines -------------------------------------------------*/

#define LOG_ARRAY_SIZE 64

/* define for ACIPCNODDRTest*/
#define TEST_EVENT1 0x1
#define TEST_EVENT2 0x2

/* define for time Measurements */
#define CGPIO_DIR2 0xF024005C
#if (defined _TAVOR_BOERNE_)
/* work with GPIO 63*/
#define ACIPC_SET_GPIO *(UINT32 *)(0x40E0001C)=0x80000000
#define ACIPC_CLR_GPIO *(UINT32 *)(0x40E00028)=0x80000000
#else
/* work with CGPIO 32 */
#define ACIPC_SET_GPIO *(UINT32 *)(0xF0240064)|=0x00000001
#define ACIPC_CLR_GPIO *(UINT32 *)(0xF0240064)&=0xFFFFFFFE
#endif

/* this enum define the log possible events*/
//ICAT EXPORTED ENUM
typedef enum
{
	ACIPC_EMPTY_RECORD = 0,
	ACIPC_REC_ISR,
	ACIPC_WAKEUP_OCCUR,
	ACIPC_USER_CB,
	ACIPC_EVENT_SENT,
	ACIPC_STATUS_GET,
	ACIPC_DATA_SENT,
	ACIPC_DEFAULT_CB_OCCUR,
	ACIPC_DRIVER_CHANGE_STATE,
	ACIPC_DATA_READ	
}ACIPC_LogEventsE;

/*----------- Global type definitions ----------------------------------------*/
//ICAT EXPORTED STRUCT
typedef struct
{
	ACIPC_LogEventsE logEvent;
	UINT32 val;
	UINT32 ts;
}ACIPC_LogRecordS;

//ICAT EXPORTED STRUCT
typedef struct  
{
	ACIPC_LogRecordS logArr[LOG_ARRAY_SIZE];
	UINT32 nextAvailRecord;
}ACIPC_LogS;

/*----------- Global function prototypes -------------------------------------*/
void ACIPCLogRecordAdd (ACIPC_LogEventsE logEvent,UINT32 arg);


#endif  /* _ACIPC_DEBUG_H_*/
