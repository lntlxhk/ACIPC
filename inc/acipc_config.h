/*------------------------------------------------------------
(C) Copyright [2006-2008] Marvell International Ltd.
All Rights Reserved
------------------------------------------------------------*/

/************************************************************************//*                                                                      */
/* Title: Application Communication IPC Driver                          */
/*                                                                      */
/* Filename: acipc_config.h                                             */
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
#if !(defined _ACIPC_CONFIG_H_)
#define _ACIPC_CONFIG_H_

#if defined (ACIPC_GLOBLE)
/*this array define the order in which the events will be handle by the ACIPC driver.*/
#if (defined _TAVOR_BOERNE_)

const ACIPC_EventsE _acipcPriorityTable[ACIPC_NUMBER_OF_EVENTS]={
	ACIPC_DDR_READY_REQ,
	ACIPC_DDR_260_READY_REQ,
	ACIPC_DDR_RELQ_REQ,
	ACIPC_DDR_260_RELQ_REQ,
    ACIPC_DATA_IND,
    ACIPC_DATA_Q_ADRS,
	ACIPC_MSL_WAKEUP_REQ,
	ACIPC_MSL_WAKEUP_ACK,
	ACIPC_MSL_SLEEP_ALLOW,
	ACIPC_SPARE_1
};

#else /* _TAVOR_HARBELL_*/
const ACIPC_EventsE _acipcPriorityTable[ACIPC_NUMBER_OF_EVENTS]={
	ACIPC_DDR_READY_ACK,
	ACIPC_DDR_260_READY_ACK,
	ACIPC_DDR_RELQ_ACK,
	ACIPC_DDR_260_RELQ_ACK,
    ACIPC_DATA_IND,
    ACIPC_DATA_Q_ADRS,
	ACIPC_MSL_WAKEUP_REQ,
	ACIPC_MSL_WAKEUP_ACK,
	ACIPC_MSL_SLEEP_ALLOW,
	ACIPC_SPARE_1
};

#endif

#endif // ACIPC_GLOBLE

#endif /*_ACIPC_CONFIG_H_*/
