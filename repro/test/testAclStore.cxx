// Tests for repro::AclStore: which source addresses are trusted for the address, address/mask and
// "localhost" forms of an entry.

#include "repro/AbstractDb.hxx"
#include "repro/AclStore.hxx"
#include "resip/stack/Tuple.hxx"
#include "rutil/Data.hxx"

#include <iostream>
#include <map>

using namespace resip;
using namespace repro;

namespace
{

int gFailures = 0;

#define CHECK(cond) \
   do { \
      if(!(cond)) \
      { \
         gFailures++; \
         std::cerr << __FILE__ << ":" << __LINE__ << ": check failed: " #cond << std::endl; \
      } \
   } while(0)

// Keeps the records in memory
class MemoryDb : public AbstractDb
{
   public:
      bool isSane() override { return true; }

   protected:
      bool dbWriteRecord(const Table table, const Data& key, const Data& data) override
      {
         mTables[table][key] = data;
         return true;
      }

      bool dbReadRecord(const Table table, const Data& key, Data& data) const override
      {
         const Records& records = mTables[table];
         Records::const_iterator it = records.find(key);
         if(it == records.end())
         {
            return false;
         }
         data = it->second;
         return true;
      }

      void dbEraseRecord(const Table table, const Data& key, bool isSecondaryKey = false) override
      {
         mTables[table].erase(key);
      }

      Data dbNextKey(const Table table, bool first = false) override
      {
         const Records& records = mTables[table];
         Records::const_iterator it = first ? records.begin() : records.upper_bound(mLastKey[table]);
         mLastKey[table] = it == records.end() ? Data::Empty : it->first;
         return mLastKey[table];
      }

      bool dbNextRecord(const Table table, const Data& key, Data& data, bool forUpdate, bool first = false) override
      {
         return false;
      }

      bool dbBeginTransaction(const Table table) override { return true; }
      bool dbCommitTransaction(const Table table) override { return true; }
      bool dbRollbackTransaction(const Table table) override { return true; }

   private:
      typedef std::map<Data, Data> Records;
      Records mTables[MaxTable];
      Data mLastKey[MaxTable];
};

bool
trusted(AclStore& store, const char* address, TransportType transport = UDP)
{
   return store.isAddressTrusted(Tuple(address, 5060, transport));
}

void
checkLocalhost(AclStore& store)
{
   CHECK(trusted(store, "127.0.0.1"));
   CHECK(trusted(store, "127.0.1.1"));
   CHECK(!trusted(store, "127.0.0.1", TCP));
   CHECK(!trusted(store, "192.168.1.1"));
#ifdef USE_IPV6
   CHECK(trusted(store, "::1"));
   CHECK(!trusted(store, "::2"));
   // Link-local addresses are those of the other hosts on the network
   CHECK(!trusted(store, "fe80::1"));
   CHECK(!trusted(store, "fe80::a00:27ff:fe4e:66a1"));
   CHECK(!trusted(store, "2001:db8::1"));
#endif
}

void
testLocalhost()
{
   MemoryDb db;
   {
      AclStore store(db);
      CHECK(!trusted(store, "127.0.0.1"));
      CHECK(store.addAcl("localhost", 0, UDP));
      checkLocalhost(store);
   }
   // Load the entries from the database
   AclStore store(db);
   checkLocalhost(store);
}

void
testAddresses()
{
   MemoryDb db;
   AclStore store(db);
   CHECK(store.addAcl("192.168.1.100", 0, UDP));
   CHECK(trusted(store, "192.168.1.100"));
   CHECK(!trusted(store, "192.168.1.101"));
   CHECK(store.addAcl("10.1.2.0/24", 0, UDP));
   CHECK(trusted(store, "10.1.2.200"));
   CHECK(!trusted(store, "10.1.3.200"));
#ifdef USE_IPV6
   CHECK(store.addAcl("[2001:db8::5]", 0, UDP));
   CHECK(trusted(store, "2001:db8::5"));
   CHECK(!trusted(store, "2001:db8::6"));
   CHECK(store.addAcl("2001:db8:0:1::/64", 0, UDP));
   CHECK(trusted(store, "2001:db8:0:1::99"));
   CHECK(!trusted(store, "2001:db8:0:2::99"));
#endif
}

}

int
main()
{
   testLocalhost();
   testAddresses();

   if(gFailures == 0)
   {
      std::cerr << "All OK" << std::endl;
      return 0;
   }
   std::cerr << gFailures << " check(s) failed" << std::endl;
   return -1;
}
