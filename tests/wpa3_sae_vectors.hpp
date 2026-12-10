// GERADO por tests/wpa3_sae_gen.py (Python independente). Nao editar a mao.
#pragma once
// Vetores de WPA3-SAE (H2E, P-256, SHA-256), PTK-SHA256 e AES-CMAC (RFC 4493).
namespace sae_vec {
inline constexpr const char* SSID = "GiraLab-SAE";
inline constexpr const char* PASSWORD = "senha-teste-123";
inline constexpr const char* RAND_A = "7786d719ee0d780e5e799527932acdcc30c9064c0e604c7c220fff3e922bbda7";
inline constexpr const char* MASK_A = "d5b36267637c6606a78450f462adb40ba32264b040556dac2400683a145c87fe";
inline constexpr const char* RAND_B = "861f7e05f32f3357cc1fa3a2d0c9609f4de9144af9ab22c629c51c2c31714df0";
inline constexpr const char* MASK_B = "8504983b17311b3ec4a153996585899f0e8cbb33b2a726d61a9c30cafc51ad5f";
inline constexpr const char* PWE_X = "ad4eabacddd3290aad05f8dd854e0dd09f3558210774a6bf13cd0173a92d959d";
inline constexpr const char* PWE_Y = "0c4f47b59dde8fc50f40fe3965ecaef16a2af93e4e788e242390665c861513f7";
inline constexpr const char* SCALAR_A = "4d3a39825189de1405fde61bf5d881d81704704ea79e1ba352569cb5aa252054";
inline constexpr const char* ELEM_A = "977710cb4dff024b0f4fdc930ddca29e30371ed5aa6e7fa2417a115e61e87986e3387c83c9ec0c0403861cf1fb08b8fbf56f84b64710bbb5c10324dd90b9257d";
inline constexpr const char* SCALAR_B = "0b2416420a604e9590c0f73c364eea3e9f8ed4d1053aab1750a78234315fd5fe";
inline constexpr const char* ELEM_B = "4c407196e997bfc6f6a069b61f071cf870ad5b635320ae2a144f5c5a479e91c55c11e620ab75ed1d7eeecc09c9b581b0d65387a4550920de386af57da82ffd00";
inline constexpr const char* K_X = "25dc89f3059d47f6f0e28ec649577eb6ebd5e9b4ccf81435c26d2e3f77e53c4f";
inline constexpr const char* KCK = "f5c43031550d5eac1434a81d25069bfec4ee9c421020bdfb8b41e4dcdce9e475";
inline constexpr const char* PMK = "ba734637c9fc9e6d120d5a72fa4e34394960bee7014998dbfd7a6b3e70a433f0";
inline constexpr const char* CONFIRM_A_SC1 = "311c8d9380eb39c732dac2b7a839fef0c12e7b75b4c5cb8789a716a485e4332c";
inline constexpr const char* PTK_AA = "020000000001";
inline constexpr const char* PTK_SPA = "020000000002";
inline constexpr const char* PTK_ANONCE = "d9feaf290abe7a71068b95e1647359c15d2c43d2d061c1fab4ac959d77259fb3";
inline constexpr const char* PTK_SNONCE = "a4f0f57a109459cd34adaf13ae509b8a432baeb3423416c78619885699e1bce3";
inline constexpr const char* PTK = "4e391f19104401cf3d601ef123cf12b9ddd95156afc6a43bfc9643a48a353a1727f01f281bd90bfae7067a18ca37d911";
inline constexpr const char* CMAC_KEY = "2b7e151628aed2a6abf7158809cf4f3c";
inline constexpr const char* CMAC_MSG_0 = "";
inline constexpr const char* CMAC_TAG_0 = "bb1d6929e95937287fa37d129b756746";
inline constexpr const char* CMAC_MSG_1 = "6bc1bee22e409f96e93d7e117393172a";
inline constexpr const char* CMAC_TAG_1 = "070a16b46b4d4144f79bdd9dd04a287c";
inline constexpr const char* CMAC_MSG_2 = "000102030405060708090a0b0c0d0e0f10111213";
inline constexpr const char* CMAC_TAG_2 = "b917fe970f3d5a2d722211c6d7329416";
inline constexpr const char* CMAC_MSG_3 = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627";
inline constexpr const char* CMAC_TAG_3 = "e54a9f1335b8fbc47a6ebbbbf6c52e45";
inline constexpr const char* CMAC_MSG_4 = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f";
inline constexpr const char* CMAC_TAG_4 = "95e64c86f13f39a1e8015c2e920159ea";
} // namespace sae_vec
