/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/************************************************************************//*                                                                      */
/* Title: Application Communication IPC Driver                          */
/*                                                                      */
/* Filename: acipc_types.h                                             */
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

#if !(defined _ACIPC_TYPES_H_)
#define _ACIPC_TYPES_H_

#include "acipc.h"
#if (defined ENV_STINGER)
	#include "acipc_wince.h"
	#define INTC_InterruptInfo	  UINT32
	#define PM_PowerStatesE		  UINT32
	#define PRM_WU_SRVC_AC_IPC 0
      #define PM_PS_ANY_DSTATE 0
	
	
#else
	#include "intc.h"
	#include "gpio.h"
#endif

#include "acipc_def.h"

#if (defined _TAVOR_BOERNE_)

#else
//#include "rm.h"
#endif

/*----------- Global type definitions ----------------------------------------*/

/* the type of the driver database*/
//ICAT EXPORTED STRUCT
typedef struct
{
	ACIPC_EventsE IIRBit;	
	ACIPC_CBModeE mode;
	UINT32 mask; /* add to support multiple events binding. see ACIPCEventBind for more details*/	
	ACIPC_RecEventCB cb;
}ACIPC_DatabaseCellS;

//ICAT EXPORTED STRUCT
typedef struct  
{
	ACIPC_DatabaseCellS eventDB[ACIPC_NUMBER_OF_EVENTS];
	ACIPC_CBModeE driverMode;
	UINT32 int0EventsCnt;
	UINT32 historicalEventStatus;       /* hold status of events that occur before the clients bind their callback*/
	UINT32 defaultCBCounter;       /* hold status of events that occur before the clients bind their callback*/
}ACIPC_DatabaseS;

typedef struct  
{
	INTC_InterruptSources intSrc;
	INTC_ISR			  isr;
}ACIPC_Interrupts;

/*----------- Global variable declarations -----------------------------------*/
#if (defined ACIPC_GLOBLE)
ACIPC_DatabaseS _acipcDatabase;
#else
extern ACIPC_DatabaseS _acipcDatabase;
#endif

#endif /*_ACIPC_TYPES_H_*/