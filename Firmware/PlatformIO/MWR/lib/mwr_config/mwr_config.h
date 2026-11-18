#ifndef mwr_config_h
#define mwr_config_h

class MWConfig
{
  public:
    typedef void (*ApplyStationFn)(String url);
    MWConfig();
    int detectMode(int source, int sink);
    void apMode();
    void stMode();
    void startServer();   // register web config routes and begin serving (works in AP or station mode)
    String readUrlFromFile();
    String readHostFromFile();
    void setApplyStationFn(ApplyStationFn fn);   // called after a stream switch, e.g. for a hot swap
  private:
    static void writeFile(fs::FS &fs, const char * path, const char * message);
    static String readFile(fs::FS &fs, const char * path);
};

#endif
