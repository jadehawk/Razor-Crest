#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <utility>
namespace fake {
inline std::vector<std::pair<std::string,std::string>> headers;
inline std::string url,method,body,response="{}";
inline bool insecure=false, complete=true, beginOk=true;
inline int redirects=-1,status=200,calls=0;
inline uint32_t timeout=0,headerTimeout=0;
}
namespace freeink {
class SecureHttpClient {
public:
 void setInsecure(){fake::insecure=true;}
 bool begin(const std::string& url){fake::url=url;fake::headers.clear();return fake::beginOk;}
 void addHeader(const std::string& n,const std::string& v){fake::headers.emplace_back(n,v);}
 void setFollowRedirects(int n){fake::redirects=n;}
 void setTimeout(uint32_t ms){fake::timeout=ms;}
 void setHeaderTimeout(uint32_t ms){fake::headerTimeout=ms;}
 void end(){}
 bool responseComplete() const{return fake::complete;}
 std::string getString() const{return fake::response;}
 int GET(){return sendRequest("GET","");}
 int sendRequest(const char* method,const std::string& body){
   ++fake::calls;fake::method=method;fake::body=body;return fake::status;
 }
 int GET(const std::function<bool(const uint8_t*,size_t)>& sink,
         const std::function<bool()>& abort){
   ++fake::calls;fake::method="GET";
   if(abort && abort())return -1;
   if(!sink(reinterpret_cast<const uint8_t*>(fake::response.data()),fake::response.size()))return -1;
   return fake::status;
 }
};
}
