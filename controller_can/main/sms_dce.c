//ПРИЕМ/ПЕРЕДАЧА SMS через GSM-модуль с помощью компонента "esp_modem"
//объявление используемых функций из других подключенных файлов *
#include "app_priv.h"                                            
//подключение пользовательских значений                          
#include "app_const.h"                                           
//подключение общих программ                                     
#include <stdint.h>                                              
#include "stdio.h"                                               
#include "string.h"                                              
#include <stdlib.h>                                              
#include "freertos/FreeRTOS.h"                                   
#include "freertos/task.h"                                       
#include "esp_log.h"                                             
#include "esp_err.h"                                             
#include "esp_system.h"                                          
#include "driver/gpio.h"                                         
#include "driver/uart.h"                                         
//предназначена для хранения пар ключ-значение во флэш-памяти    
#include <nvs_flash.h>                                        

extern uint8_t flag_msg;//флаг сформированного сообщения в формате mqtt                
extern uint16_t subs[3];//коды подписки полученные через sms                           
extern char topic_on_sms[20];//строка топика для передачи через sms                    
extern char data_on_sms[10];//строка данных для передачи через sms                     
extern uint8_t f_reg;//Признак регистрации модема в сотовой сети; 0 - не зарегистрирован                                                                                       
extern TaskHandle_t TaskHandleSMSmodemDCE;//дескриптор задачи 
                                   
//Программа выполнения задачи получения/отправки SMS через GSM-модем
void sms_modem_dce(void *arg)                                           
{ 
    
}    

 //Данная функция вызывается для создания задачи для ОС                                                                                                                  
 void init_sms_modem_dce()                                                             
 {	                                                                               
 	xTaskCreate(sms_modem_dce,"SMSmodemDCE",4096,NULL,SMS_MODEM_PRIO,&TaskHandleSMSmodemDCE);
 	// Проверим, создалась ли задача                                               
 	if(TaskHandleSMSmodemDCE != NULL) {                                               
 		printf("TASK SMS MODEM DCE create!\n");                                        
 	} else printf("TASK SMS MODEM DCE FAILED!\n");                                     
 }                                                                                 