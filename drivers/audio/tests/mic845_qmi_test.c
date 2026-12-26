#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../mic845_qmi.h"
int main(void)
{
	uint8_t request[21];
	const uint8_t expected[] = {0,0x34,0x12,0x20,0,14,0,1,4,0,0,0,0,0,0x10,4,0,2,0,0,0};
	mic845_qmi_request(request,0x1234,0x20,0,2);
	assert(memcmp(request,expected,sizeof(expected))==0);
	uint8_t response[21] = {2,0x34,0x12,0x20,0,7,0,2,4,0,0,0,0,0};
	uint16_t result=99,error=99;
	assert(mic845_qmi_result(response,14,0x1234,0x20,&result,&error));
	assert(result==0 && error==0);
	for (unsigned n=0;n<14;n++) assert(!mic845_qmi_result(response,n,0x1234,0x20,&result,&error));
	assert(!mic845_qmi_result(response,14,0x1235,0x20,&result,&error));
	assert(!mic845_qmi_result(response,14,0x1234,0x21,&result,&error));
	response[10]=1;response[12]=42;
	assert(mic845_qmi_result(response,14,0x1234,0x20,&result,&error));
	assert(result==1 && error==42);
	response[8]=5;assert(!mic845_qmi_result(response,14,0x1234,0x20,&result,&error));response[8]=4;
	memcpy(response+14,response+7,7);response[5]=14;
	assert(!mic845_qmi_result(response,21,0x1234,0x20,&result,&error));
	response[7]=3;response[14]=3;
	assert(!mic845_qmi_result(response,21,0x1234,0x20,&result,&error));
	puts("PASS: QMI wire request, results, truncation, correlation and duplicate TLVs");
}
