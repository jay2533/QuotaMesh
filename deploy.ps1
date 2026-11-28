cd C:\Users\parik\OneDrive\Desktop\BSDS\QuotaMesh
tar -cf ..\qm.tar --exclude=.git --exclude=*.o --exclude=*.csv .
scp ..\qm.tar jayparikh25@linux-075.khoury.northeastern.edu:~/cs6650/
ssh jayparikh25@linux-075.khoury.northeastern.edu "mkdir -p ~/cs6650/QuotaMesh && tar -xf ~/cs6650/qm.tar -C ~/cs6650/QuotaMesh && sed -i 's/\r$//' ~/cs6650/QuotaMesh/config*.txt"