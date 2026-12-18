// ПРОГРАММА УПРАЛЕНИЯ РАБОТОЙ GSM-МОДЕМА В РЕЖИМАХ SMS И
//ПЕРЕДАЧИ ЦИФРОВЫХ ДАННЫХ ЧЕРЕЗ ПРОТОКОЛЫ PPP, WSS БРОКЕРУ MQTT
//подключение пользовательских значений
#include "app_const.h"
//объявление используемых функций из других подключенных файлов *.
#include "app_priv.h"
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_netif_ppp.h"
#include "esp_modem_api.h"
#include "esp_event.h"
#include "ping/ping_sock.h"
//предназначена для хранения пар ключ-значение во флэш-памяти
#include <nvs_flash.h>                                       

extern uint8_t flag_cont;//флаг внешнего соединения
extern TaskHandle_t TaskHandleMqttWssclient;//дескриптор задачи mqtt wss client
extern uint8_t flag_msg;//флаг сформированного сообщения в формате mqtt
extern uint8_t f_reg;//Признак регистрации модема в сотовой сети;
extern uint16_t subs[3];//коды подписки полученные через sms
extern char topic_on_sms[20];//строка топика для передачи через sms
extern char data_on_sms[10];//строка данных для передачи через sms 

TaskHandle_t TaskHandleSMSmodemDCE = NULL;//дескриптор задачи sms modem
static const char *TAG = "GSMmodem";//для создания журнала с таким заголовком
static EventGroupHandle_t event_group = NULL;
static const int CONNECT_BIT = BIT0;
static const int DISCONNECT_BIT = BIT1;
static const int TASK_STOP_BIT = BIT2;
static const int TASK_STOPPED_BIT = BIT3;
esp_err_t err;
uint32_t loss_percent = 0;//потеря пакетов в % от сессии пинг
uint8_t task_cycle_counter = 0;//счетчик циклов задачи

// Функция для безопасной остановки из другой задачи
void stop_task_SMSmodemDCE(void) {
    if (TaskHandleSMSmodemDCE == NULL) return;
    xEventGroupSetBits(event_group, TASK_STOP_BIT);
    // Ждем подтверждения, что задача всё освободила и дошла до конца
    xEventGroupWaitBits(event_group, TASK_STOPPED_BIT, pdTRUE, pdTRUE, portMAX_DELAY);
}
//======Программа выполнения задачи получения/отправки SMS через GSM-модем=======
//Функция разбора строки подписки полученной от sms                         
void parsing_subs(char* text_subs)                                          
{                                                                           
	//если сброс подписок                                                     
	if(strncmp(text_subs, "inf/!#", 6)==0) {                                  
		subs[0]=subs[1]=subs[2]=0;                                              
	} else {                                                                  
	char *p = strtok(text_subs, "/");                                         
	for(uint8_t i=0; i<4; i++) {                                              
		p = strtok('\0', "/");                                                  
		if(i==0) {                                                              
			if(strncmp(p, "+", 1)==0) {                                           
				subs[0] = 0xFF;                                                     
			} else	subs[0] = htol(p);//номер узла                                
		}                                                                       
		if(i==1) {                                                              
			if(strncmp(p, "+", 1)==0) {                                           
				subs[1] = 0xFF;                                                     
			} else	subs[1] = htol(p);//код функции                               
		}                                                                       
		if(i==3) {                                                              
			if(strncmp(p, "+", 1)==0) {                                           
				subs[2] = 0xFF;                                                     
			} else	subs[2] = htol(p);//номер параметра                           
		}                                                                       
	}                                                                         
 }                                                                          
	printf("subs[0]=%d; subs[1]=%d; subs[2]=%d\n", subs[0], subs[1], subs[2]);
}
//Функция проверки регистрации в сотовой сети модема
esp_err_t test_reg(void *pvParam)
{
  // Восстанавливаем указатель на dce                                                 
  esp_modem_dce_t *dce = (esp_modem_dce_t *)pvParam;
  char d[64] = {0}; // Настроить буфер для входящих данных                
  int timeout = 2000;//максимальное время ожидания ответа на команду      
  esp_err_t error = esp_modem_at(dce,"AT+CREG?",d,timeout);                           
  if(error == ESP_OK) {                                                     
    size_t len = strlen(d);                                               
    if(len > 0) {//если что-то получено                                   
      //если в данных после "," 1 - модем регистрирован в сотовой сети      
     	for(int i=0; i<len; i++) {                                          
       	if(d[i]==',') {                                                     
       	 if(d[i+1]=='1') {                                                  
        		printf("This modem is registered!\n");                            
        		if(f_reg==0) {                                                    
        			printf("Send a message about modem GSM connection\n");          
        			//посылка sms если есть подписка                                
        			if(subs[0]!=0) {                                                
                err = esp_modem_send_sms(dce,NUM_TEL,"Modem GSM connection!");
                if (err == ESP_OK) ESP_LOGI(TAG, "SMS успешно отправлено");   
        			}                                                               
        			f_reg = 1;                                                      
              gpio_set_level(LED_WORK,1);//включить светодиод                 
        		}				                                                          
        	 } else {                                                           
        		  printf("Not registered!\n");                                    
              f_reg = 0;                                                      
              gpio_set_level(LED_WORK,0);//выключить светодиод                
        	 }                                                                  
        	  break;                                                            
          }                                                                   
        }                                                                    
      }                                                                     
    }
  return error;
}  
void sms_modem_dce(void *pvParam)                                        
{ 
  // Восстанавливаем указатель на dce
  esp_modem_dce_t *dce = (esp_modem_dce_t *)pvParam;
  // Настроить буфер для входящих данных                                                                   
  char data[BUF_SIZE] = {0}; 
  int timeout = 2000;//максимальное время ожидания ответа на команду
  esp_modem_at(dce,"AT+CMGF=1",data,timeout);//Включаем текстовый режим для SMS
  esp_modem_at(dce,"AT+CSCS=\"GSM\"",data,timeout);//Кодировка текста стандартная GSM
  esp_modem_at(dce,"AT+CNMI=0,0,0,0,0",data,timeout);//Модем сохраняет SMS на  Sim-карту
  esp_modem_at(dce,"AT+CMGD=1,4",data,timeout*2);//Удалить все SMS-сообщения с SIM-карты
  //----Чтение из nvs памяти строки подписки полученной из sms ----------                   
  // и формирование кодов подписки: subs[3]		                                
  	nvs_handle_t my_handle;                                                   
  	//инициализация раздела флеш-памяти user_nvs                              
  	esp_err_t ret = nvs_flash_init_partition("user_nvs");                     
  	if (ret != ESP_OK) {                                                      
  			printf("Failed to init NVS user_nvs\n");                              
  	}                                                                         
  	//открытие раздела флеш-памяти "user_nvs" с пространством имен "gsm_modem"
  	ret = nvs_open_from_partition("user_nvs", "gsm_modem",                    
        		NVS_READONLY, &my_handle);                                        
  	if (ret != ESP_OK) {                                                      
  			printf("Failed open user_nvs/gsm_modem\n");			                      
  	} else {                                                                  
  	char subs[20];                                                          
  	//чтение строки подписки                                                  
  	size_t required_size;                                                     
  	nvs_get_str(my_handle, "subs", NULL, &required_size);                     
  	char *s = malloc(required_size);                                          
  	nvs_get_str(my_handle, "subs", s, &required_size);                        
  	strcpy(subs, s);
    free(s);		                                                      
  	parsing_subs(subs);//разбор строки, формирование subs[3]                            
    }                                                                          
   //--------------------------------------------------------------------
  while(1) {//основной цикл задачи
    // Проверяем, не пришел ли сигнал остановки (без блокировки)
      EventBits_t bits = xEventGroupGetBits(event_group);
      if (bits & TASK_STOP_BIT) {
        break; // Выходим из цикла для очистки
      }
    //Проверка регистрации в сотовой сети модема
    err = test_reg(dce);
    if(err == ESP_OK) {
    /*
    err = esp_modem_at(dce,"AT+CREG?",data,timeout);
    if(err == ESP_OK) {
      size_t len = strlen(data);
      if(len > 0) {//если что-то получено                                               
      printf("Modem GSM /AT+CREG?/: %s\n", data);                       
      //если в данных после "," 1 - модем регистрирован в сотовой сети
      	for(int i=0; i<len; i++) {                                    
      	if(data[i]==',') {                                            
      	 if(data[i+1]=='1') {                                          
      		printf("This modem is registered!\n");                      
      		if(f_reg==0) {                                              
      			printf("Send a message about modem GSM connection\n");    
      			//посылка sms если есть подписка                          
      			if(subs[0]!=0) {  
              err = esp_modem_send_sms(dce,NUM_TEL,"Modem GSM connection!");
              if (err == ESP_OK) ESP_LOGI(TAG, "SMS успешно отправлено");       
      			}                                                         
      			f_reg = 1;                                                
      		}				                                                    
      	 } else {                                                      
      		  printf("Not registered!\n");                                
      		  f_reg = 0;                                                  
      	 }                                                             
      	  break;                                                        
        }                                                             
      }                                                               
     } 
    */
    //Чтение входящих SMS                                                               
    	if(f_reg==1) {
        //Вывести список всех SMS из памяти модуля    		
    		esp_modem_at_raw(dce,"AT+CMGL=\"REC UNREAD\"\r",data,"OK","FAIL",timeout*5); 
        size_t len = strlen(data); 
    		//if(len>0 && data[len-1]=='\n') {//если что-то получено 
        if(len>0) {//если что-то получено                                                              
    		printf("Modem GSM, read SMS: %s\n", data);                                        
    		// Создаем копию буфера, так как strtok изменяет строку                         
    		char text_uart[BUF_SIZE];                                                       
    		for(int n=0; n<=len; n++) {                                                     
    			text_uart[n] = data[n];                                                       
    		}                                                                               
    	//В принятом сообщение указывается: номер телефона, время, само сообщение.Типа:   
    	/*                                                                                
    	+CMGL: 1,"REC UNREAD","+7XXXXXXXXXX","","26/07/15,13:05:38+12"                    
    	ky-ky!                                                                            
    	*/                                                                                
    	//Считаем, что за цикл приходит не более 1 сообщения.                             
    	uint8_t ft = 0;//флаг признака строки с номером телефона                          
    	char phone[20] = {0};//номер телефона                                             
    	uint8_t max_len = 128;//максимальная длина текста sms                             
    	char text_sms[129] = {0};//текст sms                                              
    	char *line = strtok(text_uart, "\r\n");                                           
    	while (line != NULL) {                                                            
        if (ft == 1) {                                                                  
        // Если на предыдущем шаге номер совпал, текущая строка — это текст SMS         
          snprintf(text_sms, max_len, "%s", line);                                      
          break; // Выходим из цикла, так как текст SMS получен                         
        }                                                                               
    		// Ищем строку метаданных, которая начинается с +CMGL:                          
        if (strncmp(line, "+CMGL:", 6) == 0) {                                          
          // Проверяем, есть ли искомый номер телефона в этой строке метаданных         
          if (strstr(line, NUM_TEL) != NULL) {                                          
            ft = 1;                                                                     
    				strcpy(phone, NUM_TEL);                                                     
          }                                                                             
        }                                                                               
        line = strtok(NULL, "\r\n");                                                    
      }                                                                                 
    	if(ft==1) {//получено сообщение sms                                               
    		printf("SMS received\n   Phone: %s\n   Text SMS: %s\n", phone, text_sms);          
    		//Удалить все SMS-сообщения с SIM-карты	                                        
    		esp_modem_at(dce,"AT+CMGD=1,4",data,timeout*2);		                                                        
    		//ДАЛЕЕ ОБРАБОТКА ПОСТУПИВШЕГО СООБЩЕНИЯ                                        
    		if(strcmp(phone, NUM_TEL)==0) {//номер телефона соответствует                   
    			if(strncmp(text_sms, "com", 3)==0) {//команда изменения                       
    			//разбор sms на topik, данные, если есть символ ":" и запуск                  
    			char *sim = strchr(text_sms, ':');                                            
    			if(sim!=0){					                                                          
    				char *dat = NULL;                                                           
    				dat = sim + 1;//Указываем dat на следующий символ после двоеточия           
      				// Удаляем пробел в начале данных, если он есть                           
      				if (*dat == ' ') {                                                        
          				dat++;                                                                
      				}                                                                         
    				//удаляем символы "\n", "\r". Обычно подставляются автоматически            
    				//при отсылке sms.                                                          
    				size_t size = strlen(dat);                                                  
    				if(size>0&&(dat[size-1]=='\n'||'\r')) {                                     
    					dat[size-1] = '\0';                                                       
    				}									                                                          
    				char *topic = strtok(text_sms, ":");                                        
    				int topic_len = strlen(topic);                                              
    				int dat_len = strlen(dat);                                                  
    				//printf("Dat: %s, dat_len: %d\n", dat, dat_len);					                  
    				mqtt_msg_in(topic_len, topic, dat_len, dat);                                
    			}                                                                             
    		 }                                                                              
    		 if(strncmp(text_sms, "inf", 3)==0) {//команда подписки					                
    			//запись в nvs память                                                         
    			nvs_handle_t my_handle;                                                       
    				//инициализация раздела флеш-памяти user_nvs                                
    				esp_err_t ret = nvs_flash_init_partition("user_nvs");                       
    				if (ret != ESP_OK) {                                                        
    					printf("Failed to init NVS user_nvs\n");                                  
    				}                                                                           
    			//открытие раздела флеш-памяти "user_nvs" с пространством имен "gsm_modem"    
    			nvs_open_from_partition("user_nvs", "gsm_modem",                              
      					NVS_READWRITE, &my_handle);							                                
    			//запись строки подписки                                                      
    			nvs_set_str(my_handle, "subs", text_sms);                                     
    			//отсылка sms подтверждения                                                   
    			char s[40] = "Received: ";                                                    
    			strcat(s, text_sms);                                                          
    			//sim800_send_sms(NUM_TEL, s);
          err = esp_modem_send_sms(dce,NUM_TEL,s);
          if (err == ESP_OK) ESP_LOGI(TAG, "SMS успешно отправлено");   
    			parsing_subs(text_sms);//разбор строки подписки и формирование subs[3]				
    		 }                                                                              
    		}                                                                               
       }								                                                                
      }	  				                                                                      
    }                                                                                   
  //Посылка сформированного сообщения от сети                                
  if(flag_msg && f_reg) {//если есть флаг сообщения и модуль зарегистрирован.
  	char msg_sms[256] = {0};                                                 
  	strcat(msg_sms, topic_on_sms);                                           
  	strcat(msg_sms, ":");                                                    
  	strcat(msg_sms, data_on_sms);                                            
  //Расшифровка сообщения			                                               
  	//разделить строку на части                                              
  	char num[3];                                                             
  	char type[4];                                                            
  	char theme[2];                                                           
  	char ordinal[3];                                                         
  	char value[6];                                                             
  	char s[40];                                                              
  	strcpy(s, msg_sms);//копирование                                         
  	char *p;                                                                 
  	p = strtok(s, "/:");                                                     
  	p = strtok('\0', "/:");                                                  
  	strcpy(num, p);                                                          
  	p = strtok('\0', "/:");                                                  
  	strcpy(type, p);                                                         
  	p = strtok('\0', "/:");                                                  
  	strcpy(theme, p);                                                        
  	p = strtok('\0', "/:");                                                  
  	strcpy(ordinal, p);                                                      
  	p = strtok('\0', "/:");                                                  
  	strcpy(value, p);                                                        
  	//printf("num: %s, type: %s,theme: %s, ordinal: %s, value: %s\n",        
  	//	 num, type, theme, ordinal, value);                                  
  	strcat(msg_sms, "\ndecoding: info/");                                    
  	//открыть nvs-память для устройства и прочитать наименования             
  	uint8_t num_d = htol(num);                                               
  	uint16_t typ = htol(type);                                               
  	uint8_t ord = atoi(ordinal);                                             
  	char d[40] = "\0";                                                       
  	char *str_name;		                                                       
  	//наименование устройства                                                
  	str_name = change_profile_nvs(num_d, 0, 'n', 4, d, 0);                   
  	strcat(msg_sms, str_name);	strcat(msg_sms, "/");		                     
  	//местоположение                                                         
  	str_name = change_profile_nvs(num_d, 0, 'n', 5, d, 0);                   
  	strcat(msg_sms, str_name);	strcat(msg_sms, "/");                        
  	//функция                                                                
  		str_name = change_profile_nvs(num_d, typ, 'n', 3, d, 0);		           
  	strcat(msg_sms, str_name);	strcat(msg_sms, "/");		                     
  	//наименование параметра                                                 
  	str_name = change_profile_nvs(num_d, typ, 't', ord, d, 0);               
  	strcat(msg_sms, str_name);	strcat(msg_sms, ":");                        
  	//значение                                                               
  	if(!strcmp(value, "0")) {                                                
  		strcpy(value, "off");                                                  
  	}                                                                        
  	if(!strcmp(value, "1")) {                                                
  		strcpy(value, "on");                                                   
  	}                                                                        
  	strcat(msg_sms, value);                                                  
  	printf("MESSAGE SMS: %s\n", msg_sms);                                    
  	//посылка sms если есть подписка                                         
  	if(subs[0]!=0) {                                                         
  		//sim800_send_sms(NUM_TEL, msg_sms);
      err = esp_modem_send_sms(dce,NUM_TEL,msg_sms);                   
      if (err == ESP_OK) ESP_LOGI(TAG, "SMS успешно отправлено");
  	}		                                                                     
  	flag_msg = 0;
   }
  }
    vTaskDelay(pdMS_TO_TICKS(TIME_SMS));
 }
  //Обязательная очистка всех выделенных ресурсов - пока нет
  
  //Сообщаем вызывающему коду, что задача завершилась
  TaskHandleSMSmodemDCE = NULL;
  xEventGroupSetBits(event_group, TASK_STOPPED_BIT);
  //Самоудаление
  vTaskDelete(NULL);                                                                  
} 
//Данная функция вызывается для создания задачи для ОС                                              
void init_sms_modem_dce(esp_modem_dce_t *dce)                                                                           
{	                                                                                                 
 	xTaskCreate(sms_modem_dce,"SMSmodemDCE",4096,(void *)dce,SMS_MODEM_PRIO,&TaskHandleSMSmodemDCE);          
 	// Проверим, создалась ли задача                                                                   
 	if(TaskHandleSMSmodemDCE != NULL) {                                                                
 		printf("TASK SMS MODEM DCE create!\n");                                                          
 	} else printf("TASK SMS MODEM DCE FAILED!\n");                                                     
}  
//==================================================================
//изменение в канале ррр
static void on_ppp_changed(void *arg, esp_event_base_t event_base,
                           int32_t event_id, void *event_data)
{
    ESP_LOGI(TAG, "PPP state changed event %" PRIu32, event_id);
    if (event_id == NETIF_PPP_ERRORUSER) {
        //Событие прерывания пользователем от esp-netif
        esp_netif_t **p_netif = event_data;
        ESP_LOGI(TAG, "User interrupted event from netif:%p", *p_netif);
    }
}
//событие получения IP адреса
static void on_ip_event(void *arg, esp_event_base_t event_base,
                        int32_t event_id, void *event_data)
{
    ESP_LOGD(TAG, "IP event! %" PRIu32, event_id);
    if (event_id == IP_EVENT_PPP_GOT_IP) {
        esp_netif_dns_info_t dns_info;

        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        esp_netif_t *netif = event->esp_netif;

        ESP_LOGI(TAG, "Modem Connect to PPP Server");
        ESP_LOGI(TAG, "~~~~~~~~~~~~~~");
        ESP_LOGI(TAG, "IP          : " IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "Netmask     : " IPSTR, IP2STR(&event->ip_info.netmask));
        ESP_LOGI(TAG, "Gateway     : " IPSTR, IP2STR(&event->ip_info.gw));
        esp_netif_get_dns_info(netif, 0, &dns_info);
        ESP_LOGI(TAG, "Name Server1: " IPSTR, IP2STR(&dns_info.ip.u_addr.ip4));
        esp_netif_get_dns_info(netif, 1, &dns_info);
        ESP_LOGI(TAG, "Name Server2: " IPSTR, IP2STR(&dns_info.ip.u_addr.ip4));
        ESP_LOGI(TAG, "~~~~~~~~~~~~~~");
        xEventGroupSetBits(event_group, CONNECT_BIT);

        ESP_LOGI(TAG, "GOT ip event!!!");
    } else if (event_id == IP_EVENT_PPP_LOST_IP) {
        ESP_LOGI(TAG, "Modem Disconnect from PPP Server");
        xEventGroupSetBits(event_group, DISCONNECT_BIT);
    } else if (event_id == IP_EVENT_GOT_IP6) {
        ESP_LOGI(TAG, "GOT IPv6 event!");

        ip_event_got_ip6_t *event = (ip_event_got_ip6_t *)event_data;
        ESP_LOGI(TAG, "Got IPv6 address " IPV6STR, IPV62STR(event->ip6_info.ip));
    }
}
// Функция, которая автоматически вызовется по окончании серии пингов
static void test_ping_end_cb(esp_ping_handle_t hdl, void *args) {
  uint32_t transmitted = 0;
  uint32_t received = 0;
  uint32_t total_time_ms = 0;
  
  // Извлекаем количество отправленных запросов (REQUEST)
  esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &transmitted,
                       sizeof(transmitted));
  // Извлекаем количество полученных ответов (REPLY)
  esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &received,
                       sizeof(received));
  // Извлекаем общую продолжительность теста
  esp_ping_get_profile(hdl, ESP_PING_PROF_DURATION, &total_time_ms,
                         sizeof(total_time_ms)); 
  // Безопасный расчет процента потерь
  if (transmitted > 0) {
    loss_percent = ((transmitted - received) * 100) / transmitted;
  }
  // Обязательно удаляем сессию пинга после завершения, чтобы не было утечки памяти
  esp_ping_delete_session(hdl);                   
}
//Функция Запуск сессии пинг
uint32_t start_my_ping(ip_addr_t target_ip) {
    esp_ping_config_t ping_config = ESP_PING_DEFAULT_CONFIG();
    ping_config.target_addr = target_ip;
    ping_config.count = 4; // 4 пакетов

    esp_ping_callbacks_t cbs = {
        .on_ping_success = NULL, 
        .on_ping_timeout = NULL,
        .on_ping_end = test_ping_end_cb, // колбэк
        .cb_args = NULL
    };

    esp_ping_handle_t ping_handle;
    esp_ping_new_session(&ping_config, &cbs, &ping_handle);
    esp_ping_start(ping_handle);
    return loss_percent;
}
// Функция программного сброса модема и программы
void reset_modem_and_program(esp_modem_dce_t *dce) {
    ESP_LOGE(TAG, "Reset modem");
  // Сброс модема и если не удается, то сброс по выводу PWX
  err = esp_modem_reset(dce);
  ESP_LOGE(TAG, "result command: esp_modem_reset - %d %s",
  		 err, esp_err_to_name(err)); 
  if(err != ESP_OK) {
    esp_modem_destroy(dce);//Уничтожает дескриптор DCE модема
    gpio_set_level(RESET_MODEM, 0); 
    vTaskDelay(pdMS_TO_TICKS(3000));//ждем 3 секунды
    gpio_set_level(RESET_MODEM, 1);
    vTaskDelay(pdMS_TO_TICKS(3000));//ждем 3 секунды
    //Инициализация UART1
    uart_config_t uart_config = {                                          
    	.baud_rate = 115200, // Скорость по умолчанию для большинства модулей
    	.data_bits = UART_DATA_8_BITS,                                       
    	.parity    = UART_PARITY_DISABLE,                                    
    	.stop_bits = UART_STOP_BITS_1,                                       
    	.flow_ctrl = UART_HW_FLOWCTRL_DISABLE,                               
    	.source_clk = UART_SCLK_DEFAULT,                                     
    };                                                                     
  uart_param_config(UART_NUM_1, &uart_config);                           
  uart_set_pin(UART_NUM_1, TX_PIN, RX_PIN, -1, -1);                      
  uart_driver_install(UART_NUM_1, BUF_SIZE * 2, 0, 0, NULL, 0);          
  // временный буфер для входящих данных                       
  uint8_t *data = (uint8_t *) malloc(BUF_SIZE);
  uart_flush_input(UART_NUM_1); // Чистим старые данные                          
  //Проверка готовности модема, команда АТ                                  
  uart_write_bytes(UART_NUM_1, "AT", 2);                                
  uart_write_bytes(UART_NUM_1, "\r\n", 2);       
  //чтение данных через UART                                                    
  int len = uart_read_bytes(UART_NUM_1,data,(BUF_SIZE - 1),10);//ожидание 10 тик
  if(len > 0) {//если что-то получено, то в конец строки 0                      
    data[len] = '\0';                                                             
    printf("Modem GSM: %s\n", data);
    //printf("data[len-4]=%c; data[len-3]=%c\n", data[len-4], data[len-3]);
    //если модем не отвечает, то повторный сброс по выводу PWX
    if(data[len-3]!='K'&&data[len-4]!='O') {
      gpio_set_level(RESET_MODEM, 0);
      vTaskDelay(pdMS_TO_TICKS(3000));//ждем 3 секунды
      gpio_set_level(RESET_MODEM, 1);  	 
    }
  }
  free(data); 
  ESP_LOGE(TAG, "Restart program");
  vTaskDelay(pdMS_TO_TICKS(3000));//ждем 3 секунды
  esp_restart();//перезапуск программы
  }		
}
//функция управления передачи данных через модем: протокол TCP/IP+РРР или sms
void gsm_modem_manager(void *arg)
{
//=====инициализация и регистрация системных компонентов=======
// Инициализировать сетевой интерфейс TCP/IP, он же esp-netif
// (должен вызываться только один раз в приложении)
ESP_ERROR_CHECK(esp_netif_init());
// Создать цикл обработки событий по умолчанию, работающий в фоновом режиме
ESP_ERROR_CHECK(esp_event_loop_create_default());
// Регистрация пользовательских обработчиков событий
ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
								 &on_ip_event, NULL));
ESP_ERROR_CHECK(esp_event_handler_register(NETIF_PPP_STATUS, ESP_EVENT_ANY_ID,
								 &on_ppp_changed, NULL));
event_group = xEventGroupCreate();//создается группа событий в FreeRTOS
//===============================================
// Configure the PPP netif 
esp_modem_dce_config_t dce_config = ESP_MODEM_DCE_DEFAULT_CONFIG(APN);
esp_netif_config_t netif_ppp_config = ESP_NETIF_DEFAULT_PPP();
//конфигурация DTE
esp_modem_dte_config_t dte_config = ESP_MODEM_DTE_DEFAULT_CONFIG();
  dte_config.uart_config.tx_io_num = TX_PIN;
  dte_config.uart_config.rx_io_num = RX_PIN;
  dte_config.uart_config.rts_io_num = UART_PIN_NO_CHANGE;
  dte_config.uart_config.cts_io_num = UART_PIN_NO_CHANGE;
  dte_config.uart_config.flow_control = ESP_MODEM_FLOW_CONTROL_NONE;
  dte_config.uart_config.rx_buffer_size = 4096;
  dte_config.uart_config.tx_buffer_size = 2048;
  dte_config.uart_config.event_queue_size = 30;
  dte_config.task_stack_size = 4096;
  dte_config.task_priority = GSM_MODEM_PRIO;
  dte_config.dte_buffer_size = 4096 / 2;
//Инициализация netif
esp_netif_t *esp_netif = esp_netif_new(&netif_ppp_config);
assert(esp_netif);
// Инициализируем SIM800C
ESP_LOGI(TAG, "Initializing esp_modem for the SIM800 module...");
esp_modem_dce_t *dce = esp_modem_new_dev(ESP_MODEM_DCE_SIM800,
                      &dte_config, &dce_config, esp_netif);
assert(dce);
xEventGroupClearBits(event_group, CONNECT_BIT | DISCONNECT_BIT); 
//Основной цикл задачи
  while (1) {
  if(flag_cont == 0)// внешнего соединения нет
  {
    //проверка установленного режима работы
    esp_modem_dce_mode_t mode;
    mode = esp_modem_get_mode(dce);
    ESP_LOGI(TAG, "Current modem mode: %d", mode);
    if(mode == ESP_MODEM_MODE_COMMAND) {
      //проверка регистрации в сотовой сети модема
      test_reg(dce);                        
      task_cycle_counter++;
      if(task_cycle_counter <10) {
        goto end;//переход в конец цикла
      }
    }
    //попытка соединения по РРР по 10 циклу задачи
    if((mode == ESP_MODEM_MODE_COMMAND)&(task_cycle_counter>=10)) {
      task_cycle_counter = 0;
    //проверка качества сигнала
    int rssi, ber;//уровень сигнала и частота ошибок
    err = esp_modem_get_signal_quality(dce, &rssi, &ber);
    if ((err != ESP_OK) | (rssi < 10)) {
      ESP_LOGE(TAG, "esp_modem_get_signal_quality failed with %d %s",
					 err, esp_err_to_name(err));
      //проверка готовности модема, команда АТ
      if(esp_modem_at(dce, "AT", NULL, 1000) != ESP_OK) {
        ESP_LOGE(TAG, "Modem not ready, resetting modem");
        reset_modem_and_program(dce);//сброс модема и программы
      }
      goto end;//переход в конец цикла        
    }
    ESP_LOGI(TAG, "Signal quality: rssi=%d, ber=%d", rssi, ber);
    //Если была создана задача обмена данными через sms, то удаляем её
    if (TaskHandleSMSmodemDCE != NULL) {
      ESP_LOGI(TAG, "Deleting sms modem task");
      stop_task_SMSmodemDCE();
      vTaskDelay(pdMS_TO_TICKS(10));//небольшая задержка
      //vTaskDelete(TaskHandleSMSmodemDCE);
      //TaskHandleSMSmodemDCE = NULL;
    }
    // переводим в Data-режим (PPPoS)    
    err =  esp_modem_set_mode(dce, ESP_MODEM_MODE_DATA);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_modem_set_mode(ESP_MODEM_MODE_DATA) failed with %d", err);
      reset_modem_and_program(dce);//сброс модема и программы
    }
    xEventGroupClearBits(event_group, CONNECT_BIT | DISCONNECT_BIT);
    ESP_LOGI(TAG, "Waiting for IP address");//ожидание IP адреса
    xEventGroupWaitBits(event_group, CONNECT_BIT | DISCONNECT_BIT, pdFALSE,
			    pdFALSE, pdMS_TO_TICKS(30000));
    //Если модем не подключен к серверу PPP, возвращаемся в командный режим
    if ((xEventGroupGetBits(event_group) & CONNECT_BIT) != CONNECT_BIT) {
      ESP_LOGW(TAG, "Modem not connected server PPP, switching back to the command mode");
      //vTaskDelay(pdMS_TO_TICKS(1000));
      err = esp_modem_set_mode(dce, ESP_MODEM_MODE_COMMAND);
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_modem_set_mode(ESP_MODEM_MODE_COMMAND) failed with %d", err);
         reset_modem_and_program(dce);//сброс модема и программы
      }
      ESP_LOGI(TAG, "Command mode restored");
      //Если не была создана задача обмена данными через sms, то создаем её
      if (TaskHandleSMSmodemDCE == NULL) {
        init_sms_modem_dce(dce);
      }
      goto end;//переход в конец цикла
     }
    }
    //проверка брокера MQTT
    mode = esp_modem_get_mode(dce);
    ESP_LOGI(TAG, "Current modem mode: %d", mode);
    if(mode == ESP_MODEM_MODE_DATA) {
      ip_addr_t target_ip;
      ipaddr_aton(BROKER_PING, &target_ip);
      uint32_t p = start_my_ping(target_ip);
      vTaskDelay(pdMS_TO_TICKS(6000));//задержка на пингование
      printf("Ping loss: %ld percent\n", p);
      if(p > 75) {//если нет ответа при пинговании
      //if(true) {//если нет ответа при пинговании
      err = esp_modem_set_mode(dce, ESP_MODEM_MODE_COMMAND);//переходим в командный режим
      if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_modem_set_mode(ESP_MODEM_MODE_COMMAND) failed with %d", err);
        reset_modem_and_program(dce);//сброс модема и программы
      }
      ESP_LOGW(TAG, "No ping broker, switching to the command mode");
      //Если не была создана задача обмена данными через sms, то создаем её
      if (TaskHandleSMSmodemDCE == NULL) {
        init_sms_modem_dce(dce);
      }
      goto end;//переход в конец цикла
    }
    //Если была создана задача обмена данными через sms, то удаляем её
    if (TaskHandleSMSmodemDCE != NULL) {
      ESP_LOGI(TAG, "Deleting sms modem task");
      stop_task_SMSmodemDCE();
      vTaskDelay(pdMS_TO_TICKS(10));//небольшая задержка
      //vTaskDelete(TaskHandleSMSmodemDCE);
      //TaskHandleSMSmodemDCE = NULL;
    }
    //если не была создана задача mqtt wss client, то создаем её
    if (TaskHandleMqttWssclient == NULL) {
      ESP_LOGI(TAG, "Starting mqtt wss client task");
      mqtt_wss_client_task();    
    }    
   } else {//это начало подключения модема, после сброса
    err = esp_modem_set_mode(dce, ESP_MODEM_MODE_COMMAND);//переходим в командный режим
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "esp_modem_set_mode(ESP_MODEM_MODE_COMMAND) failed with %d", err);
      reset_modem_and_program(dce);//сброс модема и программы
    }
    ESP_LOGI(TAG, "Initial connection after reset, command mode");
    //Если не была создана задача обмена данными через sms, то создаем её
    if (TaskHandleSMSmodemDCE == NULL) {
      init_sms_modem_dce(dce);
    }
    task_cycle_counter = 9;
    goto end;//переход в конец цикла
   }
  } else flag_msg = 0;//сброс флага форм.sms, т.к. данные уже переданы по wss
  end:
  vTaskDelay(pdMS_TO_TICKS(TIME_CYCLE));
 }
  vTaskDelete(NULL);
}
//Создание задачи: обмена данными через gsm-modem
void gsm_modem_manager_task()
{
  TaskHandle_t TaskHandleGsmModemManager = NULL;
  xTaskCreate(gsm_modem_manager, "GsmModemManager", 4096, NULL, GSM_MODEM_PRIO,
                &TaskHandleGsmModemManager);
  // Проверим, создалась ли задача
  if(TaskHandleGsmModemManager == NULL) {
    ESP_LOGE("TASK GSM modem manager", "Failed to task create"); 
  }
}