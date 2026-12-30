#include <Arduino.h>
#include <math.h>
#include "model_data.h"
#include "linear_models.h"

#include "tensorflow/lite/micro/all_ops_resolver.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_error_reporter.h"
#include "tensorflow/lite/schema/schema_generated.h"
#include "tensorflow/lite/version.h"

// Standalone inference harness for ESP32-S3.
// SoC feature order/scaling is not present in the supplied assets.
// Send model-preprocessed feature vectors over Serial; do not guess features.

static constexpr size_t TENSOR_ARENA_SIZE = 96 * 1024;
alignas(16) static uint8_t tensor_arena[TENSOR_ARENA_SIZE];
static tflite::MicroErrorReporter micro_error_reporter;
static tflite::ErrorReporter* error_reporter = &micro_error_reporter;
static tflite::AllOpsResolver resolver;
static const tflite::Model* model = nullptr;
static tflite::MicroInterpreter* interpreter = nullptr;
static TfLiteTensor *input_tensor = nullptr, *output_tensor = nullptr;
static bool soc_ready = false;

static int elements(const TfLiteTensor* t) {
  if (!t) return 0;
  int n = 1;
  for (int i = 0; i < t->dims->size; ++i) n *= t->dims->data[i];
  return n;
}
static void tensorInfo(const char* name, const TfLiteTensor* t) {
  if (!t) { Serial.printf("%s unavailable\n", name); return; }
  Serial.printf("%s type=%d count=%d dims=[", name, (int)t->type, elements(t));
  for (int i=0;i<t->dims->size;i++) Serial.printf("%s%d",i?",":"",t->dims->data[i]);
  Serial.printf("] scale=%.9g zero_point=%ld\n",t->params.scale,(long)t->params.zero_point);
}
static bool initSoc() {
  model = tflite::GetModel(g_soc_model_data);
  if (!model || model->version()!=TFLITE_SCHEMA_VERSION) {
    Serial.println("[SOC] Model/schema error."); return false;
  }
  static tflite::MicroInterpreter static_interpreter(
      model, resolver, tensor_arena, TENSOR_ARENA_SIZE, error_reporter);
  interpreter = &static_interpreter;
  if (interpreter->AllocateTensors()!=kTfLiteOk) {
    Serial.println("[SOC] AllocateTensors failed; check TFLM version/arena."); return false;
  }
  input_tensor=interpreter->input(0); output_tensor=interpreter->output(0);
  if (!input_tensor || !output_tensor ||
      input_tensor->type!=kTfLiteInt8 || output_tensor->type!=kTfLiteInt8) {
    Serial.println("[SOC] Expected INT8 input and output tensors."); return false;
  }
  if (elements(input_tensor)>256 || elements(input_tensor)<=0) {
    Serial.println("[SOC] Unsupported input size."); return false;
  }
  tensorInfo("SOC INPUT",input_tensor); tensorInfo("SOC OUTPUT",output_tensor);
  return true;
}
static bool parseValues(const String& line,float* v,size_t cap,size_t& n) {
  n=0; int p=line.indexOf(','); if(p<0) return false; ++p;
  while(p<(int)line.length()) {
    int e=line.indexOf(',',p); if(e<0)e=line.length();
    String s=line.substring(p,e); s.trim();
    if(!s.length()||n>=cap)return false;
    char* end=nullptr; float x=strtof(s.c_str(),&end);
    if(end==s.c_str()||*end!='\0'||!isfinite(x))return false;
    v[n++]=x; p=e+1;
  }
  return n>0;
}
static void runSoc(const float* x,size_t n) {
  int expected=elements(input_tensor);
  if(!soc_ready){Serial.println("[SOC] Model not ready.");return;}
  if((int)n!=expected){Serial.printf("[SOC] Expected %d inputs, got %u.\n",expected,(unsigned)n);return;}
  float scale=input_tensor->params.scale;
  if(scale<=0){Serial.println("[SOC] Invalid input quantization scale.");return;}
  for(int i=0;i<expected;i++){
    long q=lroundf(x[i]/scale)+input_tensor->params.zero_point;
    q=constrain(q,-128,127); input_tensor->data.int8[i]=(int8_t)q;
  }
  if(interpreter->Invoke()!=kTfLiteOk){Serial.println("[SOC] Invoke failed.");return;}
  Serial.println("[SOC] inference OK");
  for(int i=0;i<elements(output_tensor);i++){
    float y=((int32_t)output_tensor->data.int8[i]-output_tensor->params.zero_point)
             *output_tensor->params.scale;
    Serial.printf("output[%d]=%.7f\n",i,y);
  }
  Serial.println("Raw dequantized model output; apply target inverse-scaling if training used it.");
}
static void runSoh(const float* x,size_t n) {
  if(n!=SOH_N){Serial.printf("[SOH] Need %d features.\n",SOH_N);return;}
  Serial.printf("[SOH] raw prediction=%.7f\n",linear_predict(SOH_COEF,SOH_INTERCEPT,x,SOH_N));
  Serial.println("Confirm target scaling/units from training pipeline.");
}
static void runRul(const float* x,size_t n) {
  if(n!=RUL_N){Serial.printf("[RUL] Need %d features.\n",RUL_N);return;}
  Serial.printf("[RUL] raw prediction=%.7f\n",linear_predict(RUL_COEF,RUL_INTERCEPT,x,RUL_N));
  Serial.println("Confirm target units (cycles/hours) from training pipeline.");
}
static void help() {
  Serial.println("\nEDGE AI BMS TEST CONSOLE (115200 baud, newline)");
  Serial.println("INFO");
  Serial.println("SOC,<features...>  : exact model input count, model-preprocessed values");
  Serial.println("SOH,<9 values>     : maxV,minV,meanV,meanI,meanTemp,maxTemp,discharge_s,age,soh_prev");
  Serial.println("RUL,<7 values>     : age,soh_s,slope,meanTemp,meanI,v_rel,minV");
  Serial.println("HELP");
}
static void process(String line) {
  line.trim(); if(!line.length())return;
  String upper=line; upper.toUpperCase();
  if(upper=="HELP"||upper=="?"){help();return;}
  if(upper=="INFO"){
    Serial.printf("SoC ready=%s | SOH features=%d | RUL features=%d\n",soc_ready?"YES":"NO",SOH_N,RUL_N);
    if(soc_ready){tensorInfo("INPUT",input_tensor);tensorInfo("OUTPUT",output_tensor);} return;
  }
  float v[256];size_t n=0;
  if(!parseValues(line,v,256,n)){Serial.println("[ERR] Bad command/CSV. Type HELP.");return;}
  int comma=line.indexOf(',');String cmd=line.substring(0,comma);cmd.trim();cmd.toUpperCase();
  if(cmd=="SOC")runSoc(v,n);
  else if(cmd=="SOH")runSoh(v,n);
  else if(cmd=="RUL")runRul(v,n);
  else Serial.println("[ERR] Unknown command.");
}
void setup() {
  Serial.begin(115200);delay(1200);
  Serial.println("\nEDGE AI BMS - ESP32-S3 model deployment harness");
  soc_ready=initSoc();
  if(!soc_ready)Serial.println("[WARN] SoC model unavailable; SOH/RUL tests still work.");
  help();
}
void loop() {
  static String line;
  while(Serial.available()){
    char c=(char)Serial.read();
    if(c=='\n'||c=='\\r'){if(line.length()){process(line);line="";}}
    else if(line.length()<2048)line+=c;
    else {line="";Serial.println("[ERR] Line too long; cleared.");}
  }
}
