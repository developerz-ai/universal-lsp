#import <Foundation/Foundation.h>
#import "Order.h"
#include "money.h"

typedef enum {
    OrderStatusOpen,
    OrderStatusPaid,
} OrderStatus;

@protocol Pricer <NSObject>
- (NSInteger)priceForOrder:(Order *)order;
@end

@interface Order ()
@property (nonatomic, strong) NSMutableArray *lines;
@property (nonatomic, assign) OrderStatus status;
@end

@implementation Order

- (instancetype)initWithCustomer:(NSString *)customer {
    self = [super init];
    if (self) {
        _customer = [customer copy];
        _lines = [NSMutableArray array];
    }
    return self;
}

- (void)addLine:(NSString *)sku quantity:(NSInteger)quantity {
    [self.lines addObject:sku];
    NSLog(@"added %@", sku);
}

+ (NSString *)region {
    const char *value = getenv("SHOP_REGION");
    return value ? [NSString stringWithUTF8String:value] : @"eu";
}

@end

static NSInteger RateForRegion(NSString *region) {
    return [region isEqualToString:@"eu"] ? 10 : 12;
}

int main(int argc, const char *argv[]) {
    Order *order = [[Order alloc] initWithCustomer:@"ada"];
    [order addLine:@"sku-1" quantity:2];
    return (int)RateForRegion([Order region]);
}
