// Sample Plex responses, written by hand from the documented shapes of the PMS / plex.tv
// JSON APIs (not captured from a live server).
#pragma once

inline const char* kResources = R"([
 {"name":"Living Room","provides":"client,player","clientIdentifier":"tv-1","connections":[]},
 {"name":"Home Server","provides":"server","clientIdentifier":"srv-1","accessToken":"srvtok","owned":true,
  "connections":[
   {"protocol":"https","uri":"https://1-2-3-4.abc.plex.direct:32400","local":false,"relay":false},
   {"protocol":"https","uri":"https://192-168-1-9.abc.plex.direct:32400","local":true,"relay":false},
   {"protocol":"https","uri":"https://relay.plex.direct:8443","local":false,"relay":true}]}
])";

inline const char* kSections = R"({"MediaContainer":{"size":2,"Directory":[
 {"key":"1","title":"Movies","type":"movie"},{"key":"2","title":"TV Shows","type":"show"}]}})";

inline const char* kMovies = R"({"MediaContainer":{"size":2,"totalSize":57,"Metadata":[
 {"ratingKey":"101","type":"movie","title":"Alpha","year":1999,"duration":6000000,"thumb":"/library/metadata/101/thumb/1",
  "Media":[{"Part":[{"key":"/library/parts/55/1/file.mkv","container":"mkv","size":123456}]}]},
 {"ratingKey":102,"type":"movie","title":"Beta","viewOffset":"30000","duration":"7200000"}]}})";

inline const char* kHubs = R"({"MediaContainer":{"size":2,"Hub":[
 {"title":"Continue Watching","hubIdentifier":"home.continue","Metadata":[
   {"ratingKey":"201","type":"episode","title":"Pilot","grandparentTitle":"Show A","grandparentRatingKey":"90","grandparentThumb":"/library/metadata/90/thumb/1","index":1,"parentIndex":1},
   {"ratingKey":"101","type":"movie","title":"Alpha","viewOffset":120000,"duration":6000000,"thumb":"/library/metadata/101/thumb/1"}]},
 {"title":"On Deck","hubIdentifier":"home.ondeck","Metadata":[
   {"ratingKey":"202","type":"episode","title":"Second","grandparentTitle":"Show A","grandparentRatingKey":"90","grandparentThumb":"/library/metadata/90/thumb/1","thumb":"/library/metadata/202/thumb/1","viewOffset":5000,"index":2,"parentIndex":1},
   {"ratingKey":"301","type":"episode","title":"Other","grandparentTitle":"Show B","grandparentRatingKey":"91"}]}]}})";

inline const char* kMetadata = R"({"MediaContainer":{"size":1,"Metadata":[
 {"ratingKey":"101","type":"movie","title":"Alpha","summary":"A film.","year":1999,"duration":6000000,"viewOffset":120000,
  "contentRating":"PG","art":"/library/metadata/101/art/1","thumb":"/library/metadata/101/thumb/1",
  "Media":[{"Part":[{"key":"/library/parts/55/1/file.mkv","container":"mkv"}]}]}]}})";

inline const char* kSearch = R"({"MediaContainer":{"size":1,"Hub":[
 {"title":"Movies","type":"movie","hubIdentifier":"movie","Metadata":[{"ratingKey":"101","type":"movie","title":"Alpha"}]}]}})";

inline const char* kShowChildren = R"({"MediaContainer":{"size":2,"Metadata":[
 {"ratingKey":"91","type":"season","title":"Season 1","leafCount":10,"viewedLeafCount":4},
 {"ratingKey":"92","type":"season","title":"Season 2","leafCount":8,"viewedLeafCount":0}]}})";

inline const char* kHomeUsers = R"({"id":1,"users":[
 {"id":11,"uuid":"u-admin","title":"Cosmin","admin":true,"protected":false,"thumb":"https://plex.tv/users/a/avatar"},
 {"id":12,"uuid":"u-kid","title":"kid","friendlyName":"Kids","restricted":true,"protected":true,"thumb":""}]})";

// Metadata with no top-level duration/viewOffset in ms beyond one hour: duration only on Media.
inline const char* kMetadataNoDuration = R"({"MediaContainer":{"size":1,"Metadata":[
 {"ratingKey":"101","type":"movie","title":"Alpha","viewOffset":7200000,
  "Media":[{"duration":9000000,"Part":[{"key":"/library/parts/55/1/file.mkv","container":"mkv"}]}]}]}})";
inline const char* kMetadataNoDurationAnywhere = R"({"MediaContainer":{"size":1,"Metadata":[
 {"ratingKey":"101","type":"movie","title":"Alpha","viewOffset":7200000,
  "Media":[{"Part":[{"key":"/library/parts/55/1/file.mkv","container":"mkv"}]}]}]}})";

inline const char* kWatchedMix = R"({"MediaContainer":{"size":3,"totalSize":3,"Metadata":[
 {"ratingKey":"501","type":"movie","title":"Seen","viewCount":2,"duration":6000000},
 {"ratingKey":"502","type":"movie","title":"Half","viewCount":1,"viewOffset":120000,"duration":6000000},
 {"ratingKey":"503","type":"show","title":"Series","leafCount":10,"viewedLeafCount":4}]}})";

inline const char* kSeenMovie = R"({"MediaContainer":{"size":1,"Metadata":[
 {"ratingKey":"501","type":"movie","title":"Seen","viewCount":2,"duration":6000000,
  "Media":[{"Part":[{"key":"/library/parts/77/1/file.mkv","container":"mkv"}]}]}]}})";

// ---- Live TV / DVR samples (hand-written from the shapes Plezy's parsers accept)
inline const char* kProviders = R"({"MediaContainer":{"MediaProvider":[
 {"identifier":"com.plexapp.plugins.library","protocols":"stream,download","Feature":[{"type":"content","key":"/library/sections"}]},
 {"identifier":"tv.plex.providers.epg.cloud:3","id":"3","protocols":"livetv","Feature":[{"type":"grid","key":"/tv.plex.providers.epg.cloud:3/grid"},{"type":"search","key":"/x"}]}]}})";
inline const char* kDvrs = R"({"MediaContainer":{"Dvr":[{"key":"1","lineup":"lineup://x","lineupTitle":"Local",
 "ChannelMapping":[{"channelKey":"2.1","enabled":"1"},{"channelKey":"10","enabled":"1"},{"channelKey":"3.1","enabled":"0"}]}]}})";
inline const char* kChannels = R"({"MediaContainer":{"Channel":[
 {"id":"ch-10","key":"10","title":"Ten","channelVcn":"10","hd":true},
 {"id":"ch-3","key":"3.1","callSign":"THREE","number":"3.1"},
 {"id":"ch-2","key":"2.1","callSign":"TWO","number":"2.1","thumb":"/t/2"}]}})";
inline const char* kGrid = R"({"MediaContainer":{"Metadata":[
 {"ratingKey":"g1","key":"/x/g1","guid":"plex://episode/abc","type":"episode","title":"Pilot","grandparentTitle":"Show X","parentIndex":1,"index":1,
  "summary":"First.","thumb":"/p/1","subscriptionID":"55",
  "Media":[{"beginsAt":1699999000,"endsAt":1700002600,"channelIdentifier":"ch-2","channelCallSign":"TWO"}]},
 {"ratingKey":"g2","type":"movie","title":"Late Film","guid":"plex://movie/m1",
  "Media":[{"beginsAt":1700000000,"endsAt":1700005000,"channelIdentifier":"ch-10"},{"beginsAt":1700005000,"endsAt":1700010000,"channelIdentifier":"ch-10"}]},
 {"ratingKey":"g3","type":"movie","title":"Broken","Media":[{"beginsAt":1700000000,"endsAt":1700000000,"channelIdentifier":"ch-3"}]}]}})";
inline const char* kTune = R"({"MediaContainer":{"status":0,"MediaSubscription":[{"MediaGrabOperation":[{"Metadata":{"key":"/livetv/sessions/abc","ratingKey":"live1","title":"Pilot","duration":"3600000","Media":[{"beginsAt":"1699999000","Part":[{"id":9}]}]}}]}],
 "TranscodeSession":{"timeStamp":"1699998000","minOffsetAvailable":"0","maxOffsetAvailable":"1500"}}})";
inline const char* kTuneRefused = R"({"MediaContainer":{"status":5,"message":"No tuner available"}})";
inline const char* kTemplates = R"({"MediaContainer":{"SubscriptionTemplate":[{"MediaSubscription":[
 {"key":"t1","type":4,"title":"Record this episode","parameters":"hints%5BrecordingType%5D=1","targetLibrarySectionID":7,"targetSectionLocationID":12,"airingsType":"new","selected":true,
  "Setting":[{"id":"minVideoQuality","default":0},{"id":"replaceLowerQuality","default":false,"value":true}]},
 {"key":"t2","type":2,"title":"Record all new episodes","parameters":"hints%5BrecordingType%5D=2","targetLibrarySectionID":7,"Setting":[]}]}]}})";
inline const char* kRules = R"({"MediaContainer":{"MediaSubscription":[
 {"key":12,"type":2,"title":"Show X","airingsType":"new","librarySectionTitle":"DVR TV","createdAt":1690000000,"storageTotal":2147483648,
  "MediaGrabOperation":[
   {"id":"op9","status":"scheduled","Metadata":{"ratingKey":"r9","title":"Later","grandparentTitle":"Show X","parentIndex":1,"index":3,"Media":[{"beginsAt":1700200000,"endsAt":1700203600}]}},
   {"id":"op1","status":"grabbing","percent":"12.5","Metadata":{"ratingKey":"r1","title":"Pilot","grandparentTitle":"Show X","parentIndex":1,"index":1,"Media":[{"beginsAt":1700000000,"endsAt":1700003600}]}}]},
 {"key":"13","type":4,"title":"One Film"}]}})";
inline const char* kGrabs = R"({"MediaContainer":{"MediaGrabOperation":[
 {"id":"op1","status":"grabbing","percent":"12.5","Metadata":{"ratingKey":"r1","title":"Pilot","grandparentTitle":"Show X","parentIndex":1,"index":1,"Media":[{"beginsAt":1700000000,"endsAt":1700003600}]}},
 {"id":"op2","status":"scheduled","Metadata":{"ratingKey":"r2","title":"One Film","Media":[{"beginsAt":1700100000,"endsAt":1700106000}]}}]}})";

inline const char* kMetaStreams = R"J({"MediaContainer":{"size":1,"Metadata":[
 {"ratingKey":"101","type":"movie","title":"Alpha","summary":"A film.","year":1999,"duration":6000000,"viewOffset":120000,
  "Media":[{"videoResolution":"1080","videoCodec":"hevc","audioCodec":"eac3","container":"mkv","bitrate":12000,"width":1920,"height":1080,
   "Part":[{"key":"/library/parts/55/1/file.mkv","container":"mkv","Stream":[
     {"id":1,"streamType":1,"index":0,"codec":"hevc"},
     {"id":2,"streamType":2,"index":1,"language":"English","languageCode":"eng","displayTitle":"English (EAC3 5.1)","codec":"eac3","channels":6,"selected":true},
     {"id":3,"streamType":2,"index":2,"language":"Romanian","languageCode":"rum","displayTitle":"Romanian (AC3 5.1)","codec":"ac3","channels":6},
     {"id":4,"streamType":3,"index":3,"language":"English","languageCode":"eng","displayTitle":"English (SRT)","codec":"srt"},
     {"id":5,"streamType":3,"index":4,"language":"Romanian","languageCode":"rum","displayTitle":"Romanian (PGS)","codec":"pgs"}]}]}]}]}})J";
