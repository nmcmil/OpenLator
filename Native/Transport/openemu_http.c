// SPDX-License-Identifier: BSD-3-Clause
#include "openemu_http.h"
#include <curl/curl.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static pthread_once_t initialized=PTHREAD_ONCE_INIT;
static CURLcode initialization_result=CURLE_FAILED_INIT;
static void initialize(void) {initialization_result=curl_global_init(CURL_GLOBAL_DEFAULT);}
typedef struct {
    int descriptor;
    uint64_t maximum,written;
    OEHTTPIsCancelled cancelled;
    void *context;
    const char *failure;
} Transfer;
static int was_cancelled(Transfer *transfer) {
    if (transfer->cancelled!=NULL && transfer->cancelled(transfer->context)) {
        transfer->failure="Download canceled.";return 1;
    }
    return 0;
}
static size_t received(char *bytes,size_t size,size_t count,void *context) {
    Transfer *transfer=context;
    if (was_cancelled(transfer)) return 0;
    if (size!=0 && count>SIZE_MAX/size) {transfer->failure="Download size overflow.";return 0;}
    size_t length=size*count;
    if (length>transfer->maximum-transfer->written) {transfer->failure="Download exceeds its size limit.";return 0;}
    size_t offset=0;
    while (offset<length) {
        ssize_t result=write(transfer->descriptor,bytes+offset,length-offset);
        if (result<0 && errno==EINTR) continue;
        if (result<=0) {transfer->failure="Could not write the download.";return 0;}
        offset+=(size_t)result;
    }
    transfer->written+=length;
    return length;
}
static int progress(void *context,curl_off_t total,curl_off_t current,curl_off_t upload_total,curl_off_t upload_current) {
    (void)current;(void)upload_total;(void)upload_current;
    Transfer *transfer=context;
    if (was_cancelled(transfer)) return 1;
    if (total>0 && (uint64_t)total>transfer->maximum) {transfer->failure="Download exceeds its size limit.";return 1;}
    return 0;
}
int oe_http_get(const char *url,int descriptor,uint64_t maximum_bytes,uint32_t timeout_milliseconds,
    const char *certificate_authorities,OEHTTPIsCancelled is_cancelled,void *context,
    char *error_message,size_t error_message_capacity) {
    if (error_message!=NULL && error_message_capacity>0) error_message[0]='\0';
    if (url==NULL || descriptor<0 || maximum_bytes==0 || maximum_bytes>INT64_MAX || timeout_milliseconds==0 || timeout_milliseconds>45000) return 0;
    pthread_once(&initialized,initialize);
    if (initialization_result!=CURLE_OK) return 0;
    CURL *request=curl_easy_init();
    if (request==NULL) return 0;
    Transfer transfer={.descriptor=descriptor,.maximum=maximum_bytes,.cancelled=is_cancelled,.context=context};
    char diagnostic[CURL_ERROR_SIZE]={0};
    CURLcode result=CURLE_OK;
#define OPTION(name,value) do {result=curl_easy_setopt(request,name,value);if (result!=CURLE_OK) goto finish;} while (0)
    OPTION(CURLOPT_ERRORBUFFER,diagnostic);
    OPTION(CURLOPT_URL,url);
    OPTION(CURLOPT_PROTOCOLS_STR,"https");
    OPTION(CURLOPT_REDIR_PROTOCOLS_STR,"https");
    OPTION(CURLOPT_DISALLOW_USERNAME_IN_URL,1L);
    OPTION(CURLOPT_NETRC,(long)CURL_NETRC_IGNORED);
    OPTION(CURLOPT_FOLLOWLOCATION,1L);
    OPTION(CURLOPT_MAXREDIRS,5L);
    OPTION(CURLOPT_FAILONERROR,1L);
    OPTION(CURLOPT_CONNECTTIMEOUT_MS,(long)(timeout_milliseconds<10000 ? timeout_milliseconds : 10000));
    OPTION(CURLOPT_TIMEOUT_MS,(long)timeout_milliseconds);
    OPTION(CURLOPT_LOW_SPEED_LIMIT,1024L);
    OPTION(CURLOPT_LOW_SPEED_TIME,20L);
    OPTION(CURLOPT_NOSIGNAL,1L);
    OPTION(CURLOPT_SSL_VERIFYPEER,1L);
    OPTION(CURLOPT_SSL_VERIFYHOST,2L);
    if (certificate_authorities!=NULL) {OPTION(CURLOPT_CAINFO,certificate_authorities);}
    OPTION(CURLOPT_USERAGENT,"OpenLator/0.2");
    OPTION(CURLOPT_ACCEPT_ENCODING,"");
    OPTION(CURLOPT_MAXFILESIZE_LARGE,(curl_off_t)maximum_bytes);
    OPTION(CURLOPT_WRITEFUNCTION,received);
    OPTION(CURLOPT_WRITEDATA,&transfer);
    OPTION(CURLOPT_NOPROGRESS,0L);
    OPTION(CURLOPT_XFERINFOFUNCTION,progress);
    OPTION(CURLOPT_XFERINFODATA,&transfer);
    result=curl_easy_perform(request);
    if (result==CURLE_OK) {
        long status=0;
        result=curl_easy_getinfo(request,CURLINFO_RESPONSE_CODE,&status);
        if (result==CURLE_OK && (status<200 || status>=300 || transfer.written==0)) {
            transfer.failure="Server did not return a non-empty successful response.";
            result=CURLE_HTTP_RETURNED_ERROR;
        }
    }
finish:
    if (result!=CURLE_OK && error_message!=NULL && error_message_capacity>0) {
        const char *message=transfer.failure!=NULL ? transfer.failure : diagnostic[0]!='\0' ? diagnostic : curl_easy_strerror(result);
        snprintf(error_message,error_message_capacity,"%s",message);
    }
    curl_easy_cleanup(request);
    return result==CURLE_OK;
#undef OPTION
}
