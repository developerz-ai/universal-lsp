#import <Foundation/Foundation.h>

// How Apple's code writes an enum: the macro names the type of its values, then the enum.
typedef NS_ENUM(NSInteger, OrderState) {
    OrderStateOpen,
    OrderStatePaid = 10, // by card
    OrderStateSent API_AVAILABLE(ios(11.0)) = 20,
};

/// What may be shown at once.
typedef NS_OPTIONS(NSUInteger, OrderFlags) {
    OrderFlagsNone = 0,
    OrderFlagsGift = 1 << 0,
    OrderFlagsFragile = 1 << 1,
    OrderFlagsAll = OrderFlagsGift | OrderFlagsFragile
} NS_SWIFT_NAME(Order.Flags);

typedef NS_CLOSED_ENUM(NSInteger, OrderSide) { OrderSideBuy, OrderSideSell };

NSErrorDomain const OrderErrorDomain = @"shop.order";
typedef NS_ERROR_ENUM(OrderErrorDomain, OrderError) {
    OrderErrorEmpty = 1,
    OrderErrorLocked
};

// What is read of Objective-C is definitions and calls (docs/plugins/languages.md): a type and an
// enumerator that are named, as here, are no uses yet.
static OrderState StateOf(BOOL paid) {
    return paid ? OrderStatePaid : OrderStateOpen;
}
