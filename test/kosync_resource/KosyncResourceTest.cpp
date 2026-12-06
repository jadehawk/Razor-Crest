#include <KOReaderCredentialStore.h>
#include <KOReaderSyncClient.h>
#include <SecureHttpClient.h>
#include <HalMemory.h>
#include <cassert>
#include <algorithm>

void KOReaderCredentialStore::setCredentials(const std::string& u,const std::string& p){username=u;password=p;}
void KOReaderCredentialStore::setServerUrl(const std::string& u){serverUrl=u;}
void KOReaderCredentialStore::setCustomHeader(size_t i,const std::string& n,const std::string& v){customHeaders.at(i)={n,v};}
bool KOReaderCredentialStore::hasCredentials()const{return !username.empty()&&!password.empty();}
std::string KOReaderCredentialStore::getBaseUrl()const{return serverUrl;}
std::string KOReaderCredentialStore::getMd5Password()const{return "test-md5";}
std::string KOReaderCredentialStore::getBasicAuthorization()const{return "Basic test-fixture";}
int main(){
 auto& account=KOREADER_STORE;
 account.setCredentials("reader","fixture");
 account.setServerUrl("https://sync.example/kosync");
 account.setCustomHeader(0,"X-Proxy-Auth","fixture-proxy");
 assert(KOReaderSyncClient::authenticate()==KOReaderSyncClient::OK);
 const auto nativeHeaders=fake::headers;
 assert(nativeHeaders.size()==5);
 assert(fake::insecure);
 std::string received;
 const auto sink=[&](const uint8_t* data,size_t n){received.append(reinterpret_cast<const char*>(data),n);return true;};
 const std::string path="/api/v1/stats/overview?tz=0";
 assert(KOReaderSyncClient::readResource(path,sink)==200);
 assert(fake::headers==nativeHeaders && fake::redirects==0);
 assert(fake::headerTimeout==15000 && fake::timeout==60000);
 assert(fake::url=="https://sync.example/kosync"+path && fake::method=="GET");
 assert(received=="{}");
 account.setServerUrl("http://192.168.1.2:8080");
 assert(KOReaderSyncClient::readResource(path,sink)==200);
 assert(fake::url=="http://192.168.1.2:8080"+path);
 fake::status=401;
 assert(KOReaderSyncClient::readResource(path,sink)==401);
 fake::status=302;
 assert(KOReaderSyncClient::readResource(path,sink)==302 && fake::redirects==0);
 fake::status=200;fake::complete=false;
 assert(KOReaderSyncClient::readResource(path,sink)==0);
 fake::complete=true;
 assert(KOReaderSyncClient::readResource(path,[](const uint8_t*,size_t){return false;})==0);
 assert(KOReaderSyncClient::readResource(path,sink,[]{return true;})==0);
 const int calls=fake::calls;
 assert(KOReaderSyncClient::readResource("https://other.example",sink)==0);
 assert(KOReaderSyncClient::readResource("//other.example",sink)==0);
 fake::heap=30000;
 assert(KOReaderSyncClient::readResource(path,sink)==0);
 fake::heap=68000;
 account.setCredentials("","");
 assert(KOReaderSyncClient::readResource(path,sink)==0 && fake::calls==calls);
}
